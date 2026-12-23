#include "ui/workspaces/workshop/soft_body/soft_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/element_view.h"
#include "edit/node_shapes.h"
#include "edit/physics_cloth.h"
#include "edit/soft_edits.h"
#include "edit/soft_state.h"
#include "imgui_theme.h"
#include "localization.h"
#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/services/element_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/wheel_popup.h"

#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/physics/cloth_cage.h>
#include <whiteout/models/wem/physics/soft_fields.h>
#include <whiteout/models/wem/physics/soft_lumps.h>
#include <whiteout/models/wem/physics/soft_step.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numeric>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

constexpr u32 kNone = ~0u;
constexpr ImU32 kBrushRing = IM_COL32(240, 240, 240, 200);
/// A softness stroke: a dab each quarter radius of its path, and no more of
/// them in one frame than a large body is cast through without a hitch.
constexpr f32 kSoftDabSpacing = 0.25f;
constexpr u32 kSoftDabsAFrame = 32;
// A lump by its kind (§4.3): a bone used as it is, a copy, a surface lump.
constexpr ImU32 kBoneLump = IM_COL32(236, 196, 96, 255);
constexpr ImU32 kCopyLump = IM_COL32(120, 170, 255, 255);
constexpr ImU32 kSurfaceLump = IM_COL32(64, 214, 190, 255);
constexpr ImU32 kLumpEdge = IM_COL32(12, 14, 18, 230);
constexpr ImU32 kLumpTravel = IM_COL32(236, 238, 244, 150);
// An effect's place: its disc, its middle and the handle on its rim.
constexpr ImU32 kPlace = IM_COL32(255, 150, 60, 255);
constexpr ImU32 kKick = IM_COL32(250, 96, 96, 255);
// A Drip's site, and a travelling Bulge's line.
constexpr ImU32 kSite = IM_COL32(110, 200, 255, 255);
constexpr ImU32 kLine = IM_COL32(255, 150, 60, 255);

bool InSoft(const DocumentState& state) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
           state.workshop->tool == WorkshopState::Tool::SoftBody;
}

/// A display colour as the scene's overlay takes it: linear, which the frame
/// encodes on its way out.
Vector4f Linear(f32 r, f32 g, f32 b) {
    return Vector4f{std::pow(r, 2.2f), std::pow(g, 2.2f), std::pow(b, 2.2f), 1.0f};
}

/// Softness on a ramp that turns: red where a point keeps its own skin,
/// yellow halfway, teal where the lumps have it. A stroke has to show on any
/// model, and a paler teal did not.
Vector4f SoftInk(f32 softness) {
    const f32 t = std::clamp(softness, 0.0f, 1.0f);
    const Vector3f stiff{0.96f, 0.27f, 0.30f};
    const Vector3f half{0.98f, 0.88f, 0.42f};
    const Vector3f soft{0.10f, 0.86f, 0.80f};
    const Vector3f& from = t < 0.5f ? stiff : half;
    const Vector3f& to = t < 0.5f ? half : soft;
    const f32 k = t < 0.5f ? t * 2.0f : t * 2.0f - 1.0f;
    return Linear(from.x + (to.x - from.x) * k, from.y + (to.y - from.y) * k, from.z + (to.z - from.z) * k);
}

/// §5.3's three classes by the bones a point rides: three lanes, two for each
/// bone, one for each.
Vector4f LaneInk(u32 bones) {
    if (bones <= 1)
        return Linear(0.30f, 0.82f, 0.36f);
    if (bones == 2)
        return Linear(0.96f, 0.76f, 0.22f);
    return Linear(0.93f, 0.30f, 0.34f);
}

/// @p direction as a transform turns it, unit.
Vector3f Turned(const Vector3f& direction, const Matrix44f& transform) {
    const Vector3f moved = transform_point(direction, transform) - transform_point(Vector3f{0, 0, 0}, transform);
    const f32 length = moved.length();
    return length > 1e-12f ? moved * (1.0f / length) : direction;
}

/// How long a pixel is in the world, where @p at stands.
f32 WorldPerPixel(const tools::CameraProjection& camera, const Vector3f& at) {
    ImVec2 a, b;
    if (!tools::WorldToScreen(camera, at, &a) || !tools::WorldToScreen(camera, at + camera.right, &b))
        return 0.0f;
    const f32 pixels = std::hypot(b.x - a.x, b.y - a.y);
    return pixels > 1e-6f ? 1.0f / pixels : 0.0f;
}

/// How long a document unit is in render space.
f32 ScaleOf(const Matrix44f& toRender) {
    return (transform_point(Vector3f{1, 0, 0}, toRender) - transform_point(Vector3f{0, 0, 0}, toRender)).length();
}

/// Where origin + t · direction crosses triangle a, b, c: t, and the weights
/// of b and c there.
bool RayTriangle(const Vector3f& origin, const Vector3f& direction, const Vector3f& a, const Vector3f& b,
                 const Vector3f& c, f32& t, f32& u, f32& v) {
    const Vector3f ab = b - a;
    const Vector3f ac = c - a;
    const Vector3f p = cross(direction, ac);
    const f32 det = ab.dot(p);
    if (std::abs(det) < 1e-20f)
        return false;
    const f32 inv = 1.0f / det;
    const Vector3f s = origin - a;
    u = s.dot(p) * inv;
    if (u < 0.0f || u > 1.0f)
        return false;
    const Vector3f q = cross(s, ab);
    v = direction.dot(q) * inv;
    if (v < 0.0f || u + v > 1.0f)
        return false;
    t = ac.dot(q) * inv;
    return t > 0.0f;
}

/// @p point's weights on a, b, c, in their plane; past an edge they leave 0 to 1.
Vector3f WeightsOn(const Vector3f& point, const Vector3f& a, const Vector3f& b, const Vector3f& c) {
    const Vector3f ab = b - a;
    const Vector3f ac = c - a;
    const Vector3f ap = point - a;
    const f32 d00 = ab.dot(ab), d01 = ab.dot(ac), d11 = ac.dot(ac);
    const f32 d20 = ap.dot(ab), d21 = ap.dot(ac);
    const f32 det = d00 * d11 - d01 * d01;
    if (std::abs(det) < 1e-30f)
        return Vector3f{1, 0, 0};
    const f32 v = (d11 * d20 - d01 * d21) / det;
    const f32 w = (d00 * d21 - d01 * d20) / det;
    return Vector3f{1.0f - v - w, v, w};
}

/// Whether an effect has a place the view shows.
/// What an edit that numbered the lumps again says in the panel: how many
/// baked clips went back to their source. Nothing when none did.
void SayUnbaked(WorkshopState::Soft& soft, u32 unbaked) {
    if (unbaked == 0)
        return;
    char line[160];
    std::snprintf(line, sizeof line, i18n::tr("soft.remade.unbaked"), unbaked);
    soft.status.Done(line);
}

bool HasPlace(const wem::SoftEffect& effect) {
    return effect.kind == wem::SoftEffectKind::Bulge ||
           (effect.kind == wem::SoftEffectKind::Inflate && effect.inflate && effect.inflate->towardPlace);
}

} // namespace

SoftOverlay::SoftOverlay(UiContext& ctx, ElementOverlay& elements)
    : ctx_(ctx), elements_(elements), chooser_(ctx, elements) {}

void SoftOverlay::StandDown(edit::EditSession* session) {
    elements_.OfferEveryMesh(false);
    if (session)
        EndStroke(*session, false);
    // A setting in the hand when the tool went is put back, never journalled.
    if (session && up_ && session->ModelIndex() < session->Document().models.size())
        edit::CancelSoftEffect(session->Document(), session->ModelIndex(),
                               session->State<edit::SoftState>().hold);
    up_ = false;
    place_ = {};
    placeHover_ = PlaceDrag::None;
    placeDrag_ = PlaceDrag::None;
    placeMoved_ = false;
    siteAt_.clear();
    siteSeen_.clear();
    siteHover_ = kNone;
    siteDrag_ = kNone;
    siteMoved_ = false;
    stroking_ = false;
    chooser_.Cancel();
    LightMesh(kNone);
    hovered_ = kNone;
    lumpAt_.clear();
    lumpSeen_.clear();
    wantsMouse_ = false;
}

void SoftOverlay::LightMesh(u32 mesh) {
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    const model::Actor* actor = app.Playback().FocusActor();
    const u32 handle = actor ? actor->handle : 0;
    // A list's row lights for the frame it is under the pointer.
    std::vector<u32> lit = std::exchange(listed_, {});
    if (mesh != kNone)
        lit.push_back(mesh);
    if (litActor_ != 0 && (litActor_ != handle || lit.empty())) {
        service.SetGeosetMarks(litActor_, {});
        litActor_ = 0;
    }
    if (lit.empty() || handle == 0)
        return;
    const std::vector<std::vector<u32>>& geosets = app.Documents().ActiveState().drawn->Parts();
    std::vector<renderer::core::GeosetMark> marks;
    for (const u32 m : lit)
        if (m < geosets.size())
            for (const u32 g : geosets[m])
                marks.push_back({static_cast<i32>(g), renderer::core::kMeshElementHovered});
    service.SetGeosetMarks(handle, marks);
    litActor_ = handle;
}

void SoftOverlay::Build() {
    ViewerApp& app = ctx_.app;
    DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    model::Actor* actor = app.Playback().FocusActor();
    if (!InSoft(state) || !session || !actor || session->ModelIndex() >= session->Document().models.size()) {
        StandDown(session);
        return;
    }
    // Another document's session: what was in flight was the other's.
    if (up_ && session->Serial() != session_)
        StandDown(nullptr);
    session_ = session->Serial();
    up_ = true;
    elements_.OfferEveryMesh(true);
    WorkshopState::Soft& soft = state.workshop->soft;
    const wem::Model& owner = session->Document().models[session->ModelIndex()];
    // A body that went, by an undo or a Remove, takes what was picked of it.
    if (soft.body != 0 && owner.physics.softBody(soft.body) == nullptr) {
        soft.body = 0;
        soft.lump = kNone;
        soft.painting = false;
    }
    if (soft.body == 0) {
        soft.effect = 0;
        soft.placing = false;
        soft.kick = 0;
        soft.kicking = false;
        soft.site = kNone;
        soft.siting = false;
        soft.lining = false;
    }
    if (stroking_ && (!soft.painting || soft.body != strokeBody_ || soft.choosing))
        EndStroke(*session, true);

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    toRender_ = edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    const ImGuiIO& io = ImGui::GetIO();
    const bool blocked = io.WantCaptureMouse || io.KeyAlt;
    hovered_ = kNone;

    if (soft.choosing) {
        lumpAt_.clear();
        lumpSeen_.clear();
        wantsMouse_ = !blocked && ImGui::IsMousePosValid();
        // A quick right click puts the tool down, as the cloth's *Choose faces*.
        if (!blocked && WheelPopup::QuickRightClick()) {
            soft.choosing = false;
            chooser_.Cancel();
            LightMesh(kNone);
            return;
        }
        chooser_.Run(*session, blocked, soft.pickMeshes);
        LightMesh(soft.pickMeshes ? chooser_.HoveredMesh() : kNone);
        return;
    }
    chooser_.Cancel();
    LightMesh(kNone);
    Draw(*session);
    // The handles below are drawn from the bodies' step, which a panel's write
    // this frame has left behind.
    app.Edit().RefreshSoftTool();
    DrawPlace(*session);
    DrawKicks(*session);
    DrawSites(*session);
    DrawLine(*session);
    if (RunKick(*session, blocked) || RunLine(*session, blocked) || RunSites(*session, blocked) ||
        RunPlace(*session, blocked)) {
        wantsMouse_ = true;
        return;
    }
    if (soft.painting && soft.body != 0)
        RunBrush(*session, blocked);
    else
        RunPick(*session, blocked);
}

Vector3f SoftOverlay::PointAt(const wem::Model& model, u32 mesh, u32 vertex) const {
    const std::span<const Vector3f> posed = ctx_.app.Edit().SoftPositions(mesh);
    if (vertex < posed.size())
        return transform_point(posed[vertex], toRender_);
    const std::span<const Vector3f> rest =
        model.meshes[mesh].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    return transform_point(vertex < rest.size() ? rest[vertex] : Vector3f{0, 0, 0}, toRender_);
}

void SoftOverlay::EnsurePoints(edit::EditSession& session, u32 body) {
    edit::SoftState& st = session.State<edit::SoftState>();
    const edit::SessionKey key = edit::AtGeneration(session, body);
    if (!st.pointsFor.Stale(key))
        return;
    st.pointsFor.Mark(key);
    st.points = {};
    st.inside.clear();
    st.insideAt.clear();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (body == 0 || model.physics.softBody(body) == nullptr)
        return;
    st.points = wem::GatherSoftPoints(model, body, edit::SoftTargetOf(session.Profile()).cap);
    st.inside = wem::SoftPartsInside(model, st.points);
    for (const wem::SoftInside& found : st.inside) {
        std::vector<Vector3f>& at = st.insideAt.emplace_back();
        if (found.part.mesh >= model.meshes.size())
            continue;
        const wem::Mesh& mesh = model.meshes[found.part.mesh];
        const u32 slots[] = {found.part.material};
        const wem::SoftMeshPoints part =
            found.part.material == wem::kInvalidIndex
                ? wem::SoftPointsOfMesh(model, found.part.mesh)
                : wem::SoftPointsOfFaces(model, found.part.mesh, geom::FacesOfMaterials(mesh, slots).faces);
        const std::span<const Vector3f> positions =
            mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (const u32 v : part.vertices)
            if (v < positions.size() && st.points.inside(positions[v]))
                at.push_back(positions[v]);
    }
}

void SoftOverlay::Draw(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::SoftBody* body = soft.body != 0 ? model.physics.softBody(soft.body) : nullptr;
    lumpAt_.clear();
    lumpSeen_.clear();
    if (body == nullptr)
        return;
    EnsurePoints(session, soft.body);
    const edit::SoftState& st = session.State<edit::SoftState>();
    renderer::SceneOverlay& overlay = app.Service().Scene().Overlay();
    const f32 dpi = ImGuiDpiScale();
    // Dots stand in the scene, so the model hides the far side's: one size for
    // the body, from where its middle is. They face the view plane.
    const Vector3f middle = transform_point((st.points.low + st.points.high) * 0.5f, toRender_);
    const f32 perPixel = WorldPerPixel(camera_, middle);
    const Vector3f toEye = camera_.forward * -1.0f;
    const auto dot = [&](const Vector3f& at, f32 pixels, const Vector4f& ink) {
        const f32 half = perPixel * pixels * dpi;
        const Vector3f lifted = at + toEye * (half * 2.0f);
        overlay.AddStroke(lifted - camera_.right * half, lifted + camera_.right * half, half, toEye, ink);
    };
    const u8 show = app.OverlaysShown() ? soft.show : u8{0};
    const bool lanes = (show & WorkshopState::Soft::Lanes) != 0;
    if (perPixel > 0.0f && (lanes || (show & WorkshopState::Soft::Softness) != 0)) {
        // The layer as it stands, so a stroke shows as it is painted: found
        // once a mesh, not once a point.
        std::vector<std::span<const f32>> layers(model.meshes.size());
        for (usize m = 0; m < model.meshes.size(); ++m)
            layers[m] = model.meshes[m].attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
        for (const wem::SoftPoint& point : st.points.points) {
            const std::span<const f32> softness = layers[point.mesh];
            const f32 value = point.vertex < softness.size() ? softness[point.vertex] : point.softness;
            dot(PointAt(model, point.mesh, point.vertex), lanes ? 1.8f : 2.0f,
                lanes ? LaneInk(point.skinCount) : SoftInk(value));
        }
    }
    if (perPixel > 0.0f && (show & WorkshopState::Soft::Goal) != 0) {
        // Where the effects ask each point to be, where the lumps do not reach it.
        const wem::SoftStepResult* shown = st.preview.ResultOf(soft.body);
        if (shown != nullptr && shown->moved && shown->goal.size() == shown->posed.size()) {
            const Vector4f ink = Linear(0.98f, 0.36f, 0.80f);
            const f32 apart = st.points.size * 1e-3f;
            for (usize p = 0; p < shown->goal.size(); ++p)
                if ((shown->goal[p] - shown->posed[p]).length() > apart)
                    dot(transform_point(shown->goal[p], toRender_), 1.4f, ink);
        }
    }
    if (perPixel > 0.0f && (show & WorkshopState::Soft::Inside) != 0) {
        // The parts the body keeps clear of, where they are in its solid.
        const Vector4f ink = Linear(0.98f, 0.52f, 0.16f);
        for (usize i = 0; i < st.inside.size() && i < st.insideAt.size(); ++i) {
            const bool kept = std::any_of(body->inside.begin(), body->inside.end(), [&](const wem::SoftPart& part) {
                return part.mesh == st.inside[i].part.mesh && part.material == st.inside[i].part.material;
            });
            if (!kept)
                continue;
            for (const Vector3f& at : st.insideAt[i])
                dot(transform_point(at, toRender_), 1.6f, ink);
        }
    }
    if ((show & WorkshopState::Soft::Lumps) == 0)
        return;
    lumpAt_.assign(body->lumps.size(), ImVec2(0.0f, 0.0f));
    lumpSeen_.assign(body->lumps.size(), 0);
    const ImGuiIO& io = ImGui::GetIO();
    const f32 reach = 9.0f * dpi;
    f32 nearest = reach * reach;
    // Each where the effects put it this frame; at the bind while nothing is fed.
    const std::span<const Vector3f> carried = app.Edit().SoftLumps(soft.body, false);
    const std::span<const Vector3f> posed = app.Edit().SoftLumps(soft.body, true);
    const bool fed = carried.size() == body->lumps.size() && posed.size() == body->lumps.size();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (u32 i = 0; i < body->lumps.size(); ++i) {
        if (!tools::WorldToScreen(camera_, transform_point(fed ? posed[i] : body->lumps[i].anchor, toRender_),
                                  &lumpAt_[i]))
            continue;
        lumpSeen_[i] = 1;
        // A line from where its carrier has it.
        ImVec2 from;
        if (fed && tools::WorldToScreen(camera_, transform_point(carried[i], toRender_), &from) &&
            std::hypot(from.x - lumpAt_[i].x, from.y - lumpAt_[i].y) > 1.5f * dpi)
            dl->AddLine(from, lumpAt_[i], kLumpTravel, 1.0f * dpi);
        const f32 dx = lumpAt_[i].x - io.MousePos.x;
        const f32 dy = lumpAt_[i].y - io.MousePos.y;
        // A drop under the pointer has it: the lump behind one is not hovered.
        if (!io.WantCaptureMouse && !soft.painting && siteHover_ == kNone && ImGui::IsMousePosValid() &&
            dx * dx + dy * dy < nearest) {
            nearest = dx * dx + dy * dy;
            hovered_ = i;
        }
    }
    for (u32 i = 0; i < body->lumps.size(); ++i) {
        if (lumpSeen_[i] == 0)
            continue;
        const wem::SoftLump& lump = body->lumps[i];
        const ImVec2 at = lumpAt_[i];
        // State repaints the lump, whole.
        const bool picked = soft.lump == i;
        const bool hovered = hovered_ == i;
        const ImU32 base = lump.kind == wem::SoftLumpKind::Bone   ? kBoneLump
                           : lump.kind == wem::SoftLumpKind::Copy ? kCopyLump
                                                                  : kSurfaceLump;
        const ImU32 ink = picked && hovered ? edit::SelectedHoveredRgba()
                          : picked          ? edit::SelectedRgba()
                          : hovered         ? edit::HoveredRgba()
                                            : base;
        const f32 r = (lump.kind == wem::SoftLumpKind::Surface ? 3.5f : 4.5f) * dpi;
        // The ones that swing are filled.
        if (lump.kind == wem::SoftLumpKind::Surface) {
            dl->AddCircleFilled(at, r + 1.0f, kLumpEdge, 12);
            if (lump.swings)
                dl->AddCircleFilled(at, r, ink, 12);
            else
                dl->AddCircle(at, r - 0.5f, ink, 12, 1.5f);
            continue;
        }
        ImVec2 corners[4];
        if (lump.kind == wem::SoftLumpKind::Bone) {
            // A diamond: the bone itself.
            corners[0] = ImVec2(at.x, at.y - r);
            corners[1] = ImVec2(at.x + r, at.y);
            corners[2] = ImVec2(at.x, at.y + r);
            corners[3] = ImVec2(at.x - r, at.y);
        } else {
            const f32 h = r * 0.8f;
            corners[0] = ImVec2(at.x - h, at.y - h);
            corners[1] = ImVec2(at.x + h, at.y - h);
            corners[2] = ImVec2(at.x + h, at.y + h);
            corners[3] = ImVec2(at.x - h, at.y + h);
        }
        dl->AddConvexPolyFilled(corners, 4, lump.swings ? ink : kLumpEdge);
        dl->AddPolyline(corners, 4, lump.swings ? kLumpEdge : ink, ImDrawFlags_Closed, 1.5f);
    }
}

void SoftOverlay::RunPick(edit::EditSession& session, bool blocked) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    const bool over = !blocked && ImGui::IsMousePosValid();
    wantsMouse_ = over;
    if (!over) {
        hovered_ = kNone;
        return;
    }
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return;
    if (hovered_ != kNone) {
        soft.lump = hovered_;
        return;
    }
    // A soft point under the pointer picks its body; anything else lets the lump go.
    wem::SoftPlace under;
    u32 body = 0;
    PickSoft(session, 0, ImGui::GetIO().MousePos, under, &body);
    soft.lump = kNone;
    if (body != 0 && body != soft.body) {
        soft.body = body;
        soft.painting = false;
        soft.effect = 0;
        soft.placing = false;
    }
}

bool SoftOverlay::PickSoft(const edit::EditSession& session, u32 only, ImVec2 mouse, wem::SoftPlace& place,
                           u32* body, u32 without, Vector3f* hit) const {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    Vector3f origin, direction;
    tools::ScreenToRay(camera_, mouse, &origin, &direction);
    f32 nearest = std::numeric_limits<f32>::max();
    bool found = false;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        const std::span<const u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const std::span<const Vector3f> bind =
            mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        if (bodyOf.empty() || m == without)
            continue;
        const geom::FaceSet& faces = mesh.faceSet();
        std::size_t corner = 0;
        for (u32 f = 0; f < faces.faceCount(); corner += faces.faceValence[f], ++f) {
            const u32 valence = faces.faceValence[f];
            // A face of a body: any corner of it is the body's.
            u32 owner = 0;
            for (u32 k = 0; k < valence && owner == 0; ++k) {
                const u32 v = faces.cornerVertex[corner + k];
                if (v < bodyOf.size() && bodyOf[v] != 0 && (only == 0 || bodyOf[v] == only))
                    owner = bodyOf[v];
            }
            if (owner == 0 || valence < 3)
                continue;
            const u32 first[3] = {faces.cornerVertex[corner], faces.cornerVertex[corner + 1],
                                  faces.cornerVertex[corner + 2]};
            if (first[0] >= bind.size() || first[1] >= bind.size() || first[2] >= bind.size())
                continue;
            const Vector3f a = PointAt(model, m, first[0]);
            for (u32 k = 1; k + 1 < valence; ++k) {
                const u32 vb = faces.cornerVertex[corner + k];
                const u32 vc = faces.cornerVertex[corner + k + 1];
                if (vb >= bind.size() || vc >= bind.size())
                    continue;
                f32 t = 0.0f, u = 0.0f, v = 0.0f;
                if (!RayTriangle(origin, direction, a, PointAt(model, m, vb), PointAt(model, m, vc), t, u, v) ||
                    t >= nearest)
                    continue;
                nearest = t;
                found = true;
                place.mesh = m;
                place.face = f;
                // A place is stored in the face's first triangle: the hit is
                // carried to the bind and read there.
                place.weights = k == 1 ? Vector3f{1.0f - u - v, u, v}
                                       : WeightsOn(bind[first[0]] * (1.0f - u - v) + bind[vb] * u + bind[vc] * v,
                                                   bind[first[0]], bind[first[1]], bind[first[2]]);
                if (body)
                    *body = owner;
            }
        }
    }
    if (found && hit)
        *hit = origin + direction * nearest;
    return found;
}

void SoftOverlay::DrawPlace(edit::EditSession& session) {
    place_ = {};
    placeHover_ = PlaceDrag::None;
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::SoftBody* body = soft.body != 0 ? model.physics.softBody(soft.body) : nullptr;
    const wem::SoftEffect* effect = body != nullptr && soft.effect != 0 ? body->effect(soft.effect) : nullptr;
    if (effect == nullptr || !HasPlace(*effect))
        return;
    // The stepper is a cursor over the document: read only while it is this edit's.
    const edit::SoftState& st = session.State<edit::SoftState>();
    if (!st.preview.Current(edit::SoftPreview::KeyOf(session.Serial(), session.Generation())))
        return;
    const wem::SoftStepper* stepper = st.preview.StepperOf(soft.body);
    const wem::SoftStepResult* shown = st.preview.ResultOf(soft.body);
    if (stepper == nullptr || stepper->empty())
        return;
    const wem::SoftRig& rig = stepper->rig();
    const wem::SoftPlaceAt at = wem::ResolveSoftPlace(model, rig, effect->place);
    if (!at.valid)
        return;
    const bool posed = shown != nullptr && shown->posed.size() == rig.pointCount();
    Vector3f centre = at.at;
    Vector3f normal = at.normal;
    if (posed) {
        centre = wem::SoftPlacePosition(at, shown->posed);
        // The way it faces now: the face's own normal, on the side the bind's is.
        const std::vector<wem::SoftPoint>& points = rig.points().points;
        const Vector3f bind = cross(points[at.points[1]].at - points[at.points[0]].at,
                                    points[at.points[2]].at - points[at.points[0]].at);
        Vector3f now = cross(shown->posed[at.points[1]] - shown->posed[at.points[0]],
                             shown->posed[at.points[2]] - shown->posed[at.points[0]]);
        if (bind.dot(at.normal) < 0.0f)
            now = now * -1.0f;
        if (now.length() > 1e-12f)
            normal = now * (1.0f / now.length());
    }
    const f32 radius = effect->place.radius > 0.0f ? effect->place.radius : 0.3f * rig.points().size;
    place_.at = transform_point(centre, toRender_);
    place_.normal = Turned(normal, toRender_);
    place_.radius = radius * ScaleOf(toRender_);
    // The disc's own plane; the rim's handle is its point farthest to the right.
    Vector3f right = camera_.right - place_.normal * place_.normal.dot(camera_.right);
    if (right.length() < 1e-4f)
        right = camera_.up - place_.normal * place_.normal.dot(camera_.up);
    right = right.normalized();
    const Vector3f other = cross(place_.normal, right);
    constexpr int kSides = 48;
    ImVec2 ring[kSides];
    for (int k = 0; k < kSides; ++k) {
        const f32 angle = 6.2831853f * static_cast<f32>(k) / static_cast<f32>(kSides);
        if (!tools::WorldToScreen(camera_,
                                  place_.at + (right * std::cos(angle) + other * std::sin(angle)) * place_.radius,
                                  &ring[k]))
            return;
    }
    if (!tools::WorldToScreen(camera_, place_.at, &place_.centre) ||
        !tools::WorldToScreen(camera_, place_.at + right * place_.radius, &place_.rim))
        return;
    place_.valid = true;
    const f32 dpi = ImGuiDpiScale();
    const ImGuiIO& io = ImGui::GetIO();
    if (placeDrag_ != PlaceDrag::None) {
        placeHover_ = placeDrag_;
    } else if (!io.WantCaptureMouse && !soft.painting && !soft.placing && ImGui::IsMousePosValid()) {
        const f32 reach = 9.0f * dpi;
        if (std::hypot(io.MousePos.x - place_.rim.x, io.MousePos.y - place_.rim.y) < reach)
            placeHover_ = PlaceDrag::Rim;
        else if (std::hypot(io.MousePos.x - place_.centre.x, io.MousePos.y - place_.centre.y) < reach)
            placeHover_ = PlaceDrag::Move;
    }
    // State repaints a handle, whole.
    const auto ink = [&](PlaceDrag part) {
        return placeDrag_ == part ? edit::SelectedRgba() : placeHover_ == part ? edit::HoveredRgba() : kPlace;
    };
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddPolyline(ring, kSides, kLumpEdge, ImDrawFlags_Closed, 3.5f * dpi);
    dl->AddPolyline(ring, kSides, ink(PlaceDrag::Rim), ImDrawFlags_Closed, 1.75f * dpi);
    dl->AddCircleFilled(place_.centre, 5.5f * dpi, kLumpEdge, 16);
    dl->AddCircleFilled(place_.centre, 4.0f * dpi, ink(PlaceDrag::Move), 16);
    const f32 h = 4.0f * dpi;
    dl->AddRectFilled(ImVec2(place_.rim.x - h - 1.5f, place_.rim.y - h - 1.5f),
                      ImVec2(place_.rim.x + h + 1.5f, place_.rim.y + h + 1.5f), kLumpEdge);
    dl->AddRectFilled(ImVec2(place_.rim.x - h, place_.rim.y - h), ImVec2(place_.rim.x + h, place_.rim.y + h),
                      ink(PlaceDrag::Rim));
}

void SoftOverlay::DrawKicks(edit::EditSession& session) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::SoftBody* body = soft.body != 0 ? model.physics.softBody(soft.body) : nullptr;
    const wem::SoftEffect* jiggle = body != nullptr ? edit::SoftJiggleOf(*body) : nullptr;
    if (jiggle == nullptr || (soft.effect != jiggle->id && soft.kick == 0))
        return;
    const edit::SoftState& st = session.State<edit::SoftState>();
    if (!st.preview.Current(edit::SoftPreview::KeyOf(session.Serial(), session.Generation())))
        return;
    const wem::SoftStepper* stepper = st.preview.StepperOf(soft.body);
    const wem::SoftStepResult* shown = st.preview.ResultOf(soft.body);
    if (stepper == nullptr || stepper->empty())
        return;
    const wem::SoftRig& rig = stepper->rig();
    const bool posed = shown != nullptr && shown->posed.size() == rig.pointCount();
    const f32 dpi = ImGuiDpiScale();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (const edit::SoftKick& kick : edit::SoftKicksOf(*body)) {
        const wem::SoftPlaceAt at = wem::ResolveSoftPlace(model, rig, kick.place);
        if (!at.valid)
            continue;
        const Vector3f centre = posed ? wem::SoftPlacePosition(at, shown->posed) : at.at;
        const f32 said = kick.direction.length();
        const Vector3f way = said > 1e-9f ? kick.direction * (1.0f / said) : at.normal * -1.0f;
        // The arrow ends at the place: it comes from where the kick comes from,
        // and is longer for a harder one.
        const f32 length = rig.points().size * ScaleOf(toRender_) * (0.08f + 0.012f * std::min(kick.strength, 20.0f));
        const Vector3f tip = transform_point(centre, toRender_);
        ImVec2 a, b;
        if (!tools::WorldToScreen(camera_, tip - Turned(way, toRender_) * length, &a) ||
            !tools::WorldToScreen(camera_, tip, &b))
            continue;
        const f32 run = std::hypot(b.x - a.x, b.y - a.y);
        // State repaints it, whole.
        const ImU32 ink = soft.kick == kick.id ? edit::SelectedRgba() : kKick;
        if (run > 1.0f) {
            const ImVec2 along{(b.x - a.x) / run, (b.y - a.y) / run};
            const ImVec2 across{-along.y, along.x};
            const f32 head = std::min(9.0f * dpi, run);
            const ImVec2 neck{b.x - along.x * head, b.y - along.y * head};
            dl->AddLine(a, neck, kLumpEdge, 4.5f * dpi);
            dl->AddLine(a, neck, ink, 2.5f * dpi);
            const ImVec2 left{neck.x + across.x * head * 0.55f, neck.y + across.y * head * 0.55f};
            const ImVec2 right{neck.x - across.x * head * 0.55f, neck.y - across.y * head * 0.55f};
            dl->AddTriangleFilled(b, left, right, kLumpEdge);
            dl->AddTriangleFilled(ImVec2(b.x - along.x * 1.5f * dpi, b.y - along.y * 1.5f * dpi),
                                  ImVec2(left.x + along.x * dpi - across.x * dpi, left.y + along.y * dpi - across.y * dpi),
                                  ImVec2(right.x + along.x * dpi + across.x * dpi, right.y + along.y * dpi + across.y * dpi),
                                  ink);
        } else {
            // Seen end on: a dot.
            dl->AddCircleFilled(b, 5.5f * dpi, kLumpEdge, 16);
            dl->AddCircleFilled(b, 4.0f * dpi, ink, 16);
        }
    }
}

bool SoftOverlay::RunKick(edit::EditSession& session, bool blocked) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (!soft.kicking)
        return false;
    wem::Document& document = session.Document();
    const u32 modelIndex = session.ModelIndex();
    const wem::SoftBody* body = soft.body != 0 ? document.models[modelIndex].physics.softBody(soft.body) : nullptr;
    if (body == nullptr || !edit::SoftIsKick(*body, soft.kick)) {
        soft.kicking = false;
        return false;
    }
    if (blocked || !ImGui::IsMousePosValid())
        return false;
    // Armed: a click on the body puts the kick there.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        wem::SoftPlace under;
        if (PickSoft(session, soft.body, ImGui::GetIO().MousePos, under, nullptr)) {
            for (edit::SoftKick kick : edit::SoftKicksOf(*body)) {
                if (kick.id != soft.kick)
                    continue;
                kick.place = under;
                kick.place.radius = 0.0f;
                soft.kicking = false;
                session.Settle();
                edit::CancelSoftEffect(document, modelIndex, session.State<edit::SoftState>().hold);
                session.Commit(edit::SetSoftKick(document, modelIndex, soft.body, kick));
                break;
            }
        }
    }
    return true;
}

void SoftOverlay::EnsureSites(edit::EditSession& session, u32 body) {
    edit::SoftState& st = session.State<edit::SoftState>();
    const edit::SessionKey key = edit::AtGeneration(session, body);
    if (!st.sitesFor.Stale(key))
        return;
    st.sitesFor.Mark(key);
    st.sites = edit::SoftSitesOf(session.Document(), session.ModelIndex(), body);
}

bool SoftOverlay::RemoveSite(edit::EditSession& session, u32 site) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    wem::Document& document = session.Document();
    const u32 modelIndex = session.ModelIndex();
    std::vector<edit::SoftSite> sites = edit::SoftSitesOf(document, modelIndex, soft.body);
    if (site >= sites.size())
        return false;
    sites.erase(sites.begin() + site);
    session.Settle();
    edit::CancelSoftEffect(document, modelIndex, session.State<edit::SoftState>().hold);
    soft.site = kNone;
    edit::SoftDripReport report;
    const bool removed =
        session.Commit(edit::SetSoftSites(document, modelIndex, session.Profile(), soft.body, sites, &report));
    SayUnbaked(soft, removed ? report.unbaked : 0);
    return removed;
}

bool SoftOverlay::DeleteSite() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    const WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    if (!session || soft.body == 0 || soft.site == kNone || siteDrag_ != kNone)
        return false;
    return RemoveSite(*session, soft.site);
}

void SoftOverlay::DrawSites(edit::EditSession& session) {
    siteHover_ = kNone;
    siteAt_.clear();
    siteSeen_.clear();
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::SoftBody* body = soft.body != 0 ? model.physics.softBody(soft.body) : nullptr;
    const wem::SoftEffect* drip = body != nullptr ? edit::SoftDripOf(*body) : nullptr;
    if (drip == nullptr || soft.effect != drip->id) {
        // Its sites are the picked Drip's: with another effect up, none is in hand.
        soft.site = kNone;
        soft.siting = false;
        siteDrag_ = kNone;
        siteMoved_ = false;
        return;
    }
    const edit::SoftState& st = session.State<edit::SoftState>();
    if (!st.preview.Current(edit::SoftPreview::KeyOf(session.Serial(), session.Generation())))
        return;
    const wem::SoftStepper* stepper = st.preview.StepperOf(soft.body);
    const wem::SoftStepResult* shown = st.preview.ResultOf(soft.body);
    if (stepper == nullptr || stepper->empty())
        return;
    EnsureSites(session, soft.body);
    if (soft.site != kNone && soft.site >= st.sites.size())
        soft.site = kNone;
    const wem::SoftRig& rig = stepper->rig();
    const bool posed = shown != nullptr && shown->posed.size() == rig.pointCount();
    const f32 dpi = ImGuiDpiScale();
    const ImGuiIO& io = ImGui::GetIO();
    const f32 reach = 9.0f * dpi;
    f32 nearest = reach * reach;
    siteAt_.assign(st.sites.size(), ImVec2(0.0f, 0.0f));
    siteSeen_.assign(st.sites.size(), 0);
    for (u32 i = 0; i < st.sites.size(); ++i) {
        // The one in the hand is where the pointer has it.
        const wem::SoftPlaceAt at =
            wem::ResolveSoftPlace(model, rig, siteDrag_ == i && siteMoved_ ? siteTo_ : st.sites[i].place);
        if (!at.valid)
            continue;
        const Vector3f centre = posed ? wem::SoftPlacePosition(at, shown->posed) : at.at;
        if (!tools::WorldToScreen(camera_, transform_point(centre, toRender_), &siteAt_[i]))
            continue;
        siteSeen_[i] = 1;
        const f32 dx = siteAt_[i].x - io.MousePos.x;
        const f32 dy = siteAt_[i].y - io.MousePos.y;
        if (siteDrag_ == kNone && !io.WantCaptureMouse && !soft.painting && ImGui::IsMousePosValid() &&
            dx * dx + dy * dy < nearest) {
            nearest = dx * dx + dy * dy;
            siteHover_ = i;
        }
    }
    if (siteDrag_ != kNone)
        siteHover_ = siteDrag_;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (u32 i = 0; i < st.sites.size(); ++i) {
        if (siteSeen_[i] == 0)
            continue;
        // State repaints the drop, whole.
        const bool picked = soft.site == i;
        const bool hovered = siteHover_ == i;
        const ImU32 ink = picked && hovered ? edit::SelectedHoveredRgba()
                          : picked          ? edit::SelectedRgba()
                          : hovered         ? edit::HoveredRgba()
                                            : kSite;
        // A drop: it hangs from its site, its point on it.
        const ImVec2 at = siteAt_[i];
        const f32 r = 4.5f * dpi;
        const ImVec2 round{at.x, at.y + 2.2f * r};
        const auto drop = [&](f32 grown, ImU32 colour) {
            const f32 radius = r + grown;
            dl->AddTriangleFilled(ImVec2(at.x, at.y - grown * 1.6f), ImVec2(round.x - radius * 0.92f, round.y - radius * 0.4f),
                                  ImVec2(round.x + radius * 0.92f, round.y - radius * 0.4f), colour);
            dl->AddCircleFilled(round, radius, colour, 16);
        };
        drop(1.5f * dpi, kLumpEdge);
        drop(0.0f, ink);
    }
}

bool SoftOverlay::RunSites(edit::EditSession& session, bool blocked) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    wem::Document& document = session.Document();
    const u32 modelIndex = session.ModelIndex();
    const wem::SoftBody* body = soft.body != 0 ? document.models[modelIndex].physics.softBody(soft.body) : nullptr;
    const wem::SoftEffect* drip = body != nullptr ? edit::SoftDripOf(*body) : nullptr;
    if (drip == nullptr || soft.effect != drip->id) {
        siteDrag_ = kNone;
        siteMoved_ = false;
        return false;
    }
    const u32 strands = body->drips;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // The sites as the document has them with one changed: one entry, the
    // strands built again with it.
    const auto commit = [&](const auto& change) {
        std::vector<edit::SoftSite> sites = edit::SoftSitesOf(document, modelIndex, soft.body);
        change(sites);
        session.Settle();
        edit::CancelSoftEffect(document, modelIndex, session.State<edit::SoftState>().hold);
        edit::SoftDripReport report;
        if (session.Commit(edit::SetSoftSites(document, modelIndex, session.Profile(), soft.body, sites, &report)))
            SayUnbaked(soft, report.unbaked);
    };
    if (siteDrag_ != kNone) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // Let go, the drag is one edit; a press that went nowhere only picked it.
            const u32 which = siteDrag_;
            const bool moved = siteMoved_;
            siteDrag_ = kNone;
            siteMoved_ = false;
            if (moved)
                commit([&](std::vector<edit::SoftSite>& sites) {
                    if (which < sites.size())
                        sites[which].place = siteTo_;
                });
            return true;
        }
        // It follows the pointer over the body's own surface once it has left
        // where it was pressed.
        if (!siteMoved_ && std::hypot(mouse.x - siteDown_.x, mouse.y - siteDown_.y) < 3.0f * ImGuiDpiScale())
            return true;
        wem::SoftPlace under;
        if (PickSoft(session, soft.body, mouse, under, nullptr, strands)) {
            under.radius = 0.0f;
            siteTo_ = under;
            siteMoved_ = true;
        }
        return true;
    }
    if (blocked || !ImGui::IsMousePosValid() || soft.painting)
        return false;
    if (siteHover_ != kNone) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            soft.site = siteHover_;
            siteDrag_ = siteHover_;
            siteDown_ = mouse;
            siteMoved_ = false;
        }
        return true;
    }
    if (!soft.siting)
        return false;
    // Armed: a click on the body adds a site there, and it is the picked one.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        wem::SoftPlace under;
        if (PickSoft(session, soft.body, mouse, under, nullptr, strands)) {
            under.radius = 0.0f;
            u32 added = kNone;
            commit([&](std::vector<edit::SoftSite>& sites) {
                edit::SoftSite site;
                site.place = under;
                added = static_cast<u32>(sites.size());
                sites.push_back(site);
            });
            soft.site = added;
        }
    }
    return true;
}

void SoftOverlay::DrawLine(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::SoftBody* body = soft.body != 0 ? model.physics.softBody(soft.body) : nullptr;
    const wem::SoftEffect* effect = body != nullptr && soft.effect != 0 ? body->effect(soft.effect) : nullptr;
    if (effect == nullptr || !effect->bulge || !effect->bulge->travels) {
        soft.lining = false;
        return;
    }
    const std::vector<Vector3f>& line = effect->bulge->line;
    const edit::SoftState& st = session.State<edit::SoftState>();
    if (line.empty() || !st.preview.Current(edit::SoftPreview::KeyOf(session.Serial(), session.Generation())))
        return;
    const wem::SoftStepper* stepper = st.preview.StepperOf(soft.body);
    const wem::SoftStepResult* shown = st.preview.ResultOf(soft.body);
    if (stepper == nullptr || stepper->empty())
        return;
    const wem::SoftRig& rig = stepper->rig();
    const std::vector<wem::SoftPoint>& points = rig.points().points;
    const bool posed = shown != nullptr && shown->posed.size() == rig.pointCount();
    // Each point rides the body's point nearest it at the bind.
    std::vector<ImVec2> at;
    for (const Vector3f& point : line) {
        Vector3f where = point;
        if (posed) {
            usize best = 0;
            f32 least = std::numeric_limits<f32>::max();
            for (usize p = 0; p < points.size(); ++p)
                if (const f32 d = (points[p].at - point).length(); d < least) {
                    least = d;
                    best = p;
                }
            where = shown->posed[best] + (point - points[best].at);
        }
        ImVec2 pixel;
        if (!tools::WorldToScreen(camera_, transform_point(where, toRender_), &pixel))
            return;
        at.push_back(pixel);
    }
    const f32 dpi = ImGuiDpiScale();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (at.size() >= 2) {
        dl->AddPolyline(at.data(), static_cast<int>(at.size()), kLumpEdge, ImDrawFlags_None, 4.0f * dpi);
        dl->AddPolyline(at.data(), static_cast<int>(at.size()), kLine, ImDrawFlags_None, 2.0f * dpi);
    }
    for (usize i = 0; i < at.size(); ++i) {
        // Its start is the larger: the swell sets out from there.
        const f32 r = (i == 0 ? 4.5f : 3.0f) * dpi;
        dl->AddCircleFilled(at[i], r + 1.5f * dpi, kLumpEdge, 12);
        dl->AddCircleFilled(at[i], r, kLine, 12);
    }
}

bool SoftOverlay::RunLine(edit::EditSession& session, bool blocked) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (!soft.lining)
        return false;
    wem::Document& document = session.Document();
    const u32 modelIndex = session.ModelIndex();
    const wem::SoftBody* body = soft.body != 0 ? document.models[modelIndex].physics.softBody(soft.body) : nullptr;
    const wem::SoftEffect* effect = body != nullptr && soft.effect != 0 ? body->effect(soft.effect) : nullptr;
    const edit::SoftState& st = session.State<edit::SoftState>();
    const wem::SoftStepper* stepper =
        st.preview.Current(edit::SoftPreview::KeyOf(session.Serial(), session.Generation()))
            ? st.preview.StepperOf(soft.body)
            : nullptr;
    if (effect == nullptr || !effect->bulge || !effect->bulge->travels) {
        soft.lining = false;
        return false;
    }
    if (blocked || !ImGui::IsMousePosValid() || stepper == nullptr || stepper->empty())
        return false;
    // A quick right click ends the line, as it puts *Choose points* down.
    if (WheelPopup::QuickRightClick()) {
        soft.lining = false;
        return true;
    }
    // Armed: each click on the body is the line's next point, where the body
    // is at the bind.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        wem::SoftPlace under;
        if (PickSoft(session, soft.body, ImGui::GetIO().MousePos, under, nullptr, body->drips)) {
            const wem::SoftPlaceAt at = wem::ResolveSoftPlace(document.models[modelIndex], stepper->rig(), under);
            if (at.valid) {
                wem::SoftEffect value = *effect;
                // A line takes the place of a chain of bones, and rides the
                // bone that carries the effect's place: with none yet, its start.
                value.bulge->chain.clear();
                value.bulge->line.push_back(at.at);
                if (value.place.mesh == wem::kInvalidIndex) {
                    const f32 radius = value.place.radius;
                    value.place = under;
                    value.place.radius = radius;
                }
                session.Settle();
                edit::CancelSoftEffect(document, modelIndex, session.State<edit::SoftState>().hold);
                session.Commit(edit::SetSoftEffect(document, modelIndex, soft.body, value));
            }
        }
    }
    return true;
}

bool SoftOverlay::RunPlace(edit::EditSession& session, bool blocked) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    wem::Document& document = session.Document();
    const wem::SoftBody* body = soft.body != 0 ? document.models[modelIndex].physics.softBody(soft.body) : nullptr;
    const wem::SoftEffect* effect = body != nullptr && soft.effect != 0 ? body->effect(soft.effect) : nullptr;
    if (effect == nullptr || !HasPlace(*effect)) {
        if (placeDrag_ != PlaceDrag::None)
            edit::CancelSoftEffect(document, modelIndex, st.hold);
        placeDrag_ = PlaceDrag::None;
        soft.placing = false;
        return false;
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (placeDrag_ != PlaceDrag::None) {
        // Let go, the drag is one edit; a press that never left where it was
        // pressed held nothing, and is none.
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            placeDrag_ = PlaceDrag::None;
            session.Settle();
            u32 unbaked = 0;
            if (session.Commit(edit::FinishSoftEffect(document, modelIndex, st.hold, &unbaked)))
                SayUnbaked(soft, unbaked);
            return true;
        }
        if (!placeMoved_ && std::hypot(mouse.x - placeDown_.x, mouse.y - placeDown_.y) < 3.0f * ImGuiDpiScale())
            return true;
        placeMoved_ = true;
        wem::SoftEffect value = *effect;
        if (placeDrag_ == PlaceDrag::Move) {
            // The middle follows the pointer over the body.
            wem::SoftPlace under = value.place;
            if (PickSoft(session, soft.body, mouse, under, nullptr)) {
                value.place = under;
                edit::TrySoftEffect(document, modelIndex, soft.body, value, st.hold);
            }
        } else if (place_.valid) {
            // The rim follows it in the disc's plane, or across the view where
            // the disc is seen edge on.
            Vector3f origin, direction;
            tools::ScreenToRay(camera_, mouse, &origin, &direction);
            const Vector3f plane = std::abs(direction.dot(place_.normal)) > 0.2f ? place_.normal : camera_.forward;
            const f32 along = direction.dot(plane);
            const f32 t = std::abs(along) > 1e-9f ? (place_.at - origin).dot(plane) / along : -1.0f;
            const f32 scale = ScaleOf(toRender_);
            if (t > 0.0f && scale > 1e-12f) {
                const f32 size = std::max(st.points.size, 1e-9f);
                value.place.radius =
                    std::clamp((origin + direction * t - place_.at).length() / scale, 0.02f * size, 1.5f * size);
                edit::TrySoftEffect(document, modelIndex, soft.body, value, st.hold);
            }
        }
        return true;
    }
    if (blocked || !ImGui::IsMousePosValid() || soft.painting)
        return false;
    if (soft.placing) {
        // Armed: a click on the body puts the place there.
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            wem::SoftEffect value = *effect;
            wem::SoftPlace under = value.place;
            if (PickSoft(session, soft.body, mouse, under, nullptr)) {
                value.place = under;
                soft.placing = false;
                session.Settle();
                u32 unbaked = 0;
                if (session.Commit(edit::SetSoftEffect(document, modelIndex, soft.body, value, &unbaked)))
                    SayUnbaked(soft, unbaked);
            }
        }
        return true;
    }
    if (placeHover_ == PlaceDrag::None)
        return false;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        session.Settle();
        placeDrag_ = placeHover_;
        placeDown_ = mouse;
        placeMoved_ = false;
    }
    return true;
}

void SoftOverlay::RunBrush(edit::EditSession& session, bool blocked) {
    ViewerApp& app = ctx_.app;
    const WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    const edit::SoftState& st = session.State<edit::SoftState>();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const f32 radius = std::max(st.brushPixels * ImGuiDpiScale(), 1.0f);
    const bool valid = ImGui::IsMousePosValid();
    if (valid && !io.WantCaptureMouse)
        ImGui::GetForegroundDrawList()->AddCircle(mouse, radius, kBrushRing, 32, 1.5f);
    const bool over = !blocked && valid;
    wantsMouse_ = over || stroking_;
    const u32 modelIndex = session.ModelIndex();
    if (!stroking_ && over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        session.Settle();
        stroking_ = true;
        strokeFirst_ = true;
        strokeBody_ = soft.body;
        strokeBefore_ = edit::CaptureSoftStroke(session.Document(), modelIndex, soft.body);
    }
    if (stroking_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        EndStroke(session, true);
        return;
    }
    if (!stroking_ || !valid)
        return;
    // Dabs along the path the pointer took since the last one, so a quick drag
    // lays down what a slow one does. A pointer that jumped is caught up with
    // over the next frames.
    std::vector<ImVec2> dabs;
    if (strokeFirst_) {
        dabs.push_back(mouse);
    } else {
        const f32 spacing = radius * kSoftDabSpacing;
        const f32 travel = std::hypot(mouse.x - lastDab_.x, mouse.y - lastDab_.y);
        const u32 count = std::min(static_cast<u32>(travel / spacing), kSoftDabsAFrame);
        for (u32 i = 1; i <= count; ++i) {
            const f32 along = spacing * static_cast<f32>(i) / travel;
            dabs.push_back(
                ImVec2(lastDab_.x + (mouse.x - lastDab_.x) * along, lastDab_.y + (mouse.y - lastDab_.y) * along));
        }
    }
    if (dabs.empty())
        return;
    strokeFirst_ = false;
    lastDab_ = dabs.back();
    // Held, Shift smooths and Ctrl does the opposite of the brush, as Skin's.
    const edit::SoftBrushMode mode = io.KeyShift   ? edit::SoftBrushMode::Smooth
                                     : !io.KeyCtrl ? st.brushMode
                                     : st.brushMode == edit::SoftBrushMode::Subtract ? edit::SoftBrushMode::Add
                                                                                     : edit::SoftBrushMode::Subtract;
    // *Value* is Set's: Add and Subtract go by the strength alone.
    const f32 value = mode == edit::SoftBrushMode::Set ? st.brushValue : 1.0f;
    wem::Model& model = session.Document().models[modelIndex];
    // Where the picture has each point that faces the eye, once for the frame.
    const std::vector<wem::SoftPoint>& points = st.points.points;
    std::vector<Vector3f> at(points.size());
    std::vector<ImVec2> pixel(points.size());
    std::vector<u8> seen(points.size(), 0);
    for (usize p = 0; p < points.size(); ++p) {
        at[p] = PointAt(model, points[p].mesh, points[p].vertex);
        seen[p] = tools::WorldToScreen(camera_, at[p], &pixel[p]) &&
                  Turned(points[p].outward, toRender_).dot(camera_.eye - at[p]) > 0.0f;
    }
    std::vector<f32> strengthOf(points.size());
    std::vector<u32> vertices;
    std::vector<f32> strengths;
    for (const ImVec2& dab : dabs) {
        // The surface under the ring's middle says how deep the dab reaches:
        // two radii from it, which takes a slope whole and leaves what stands
        // behind an arm alone. Off the body, everything under the ring.
        wem::SoftPlace under;
        Vector3f middle{0, 0, 0};
        const bool on = PickSoft(session, strokeBody_, dab, under, nullptr, kNone, &middle);
        const f32 reach = on ? 2.0f * radius * WorldPerPixel(camera_, middle) : 0.0f;
        std::fill(strengthOf.begin(), strengthOf.end(), 0.0f);
        bool any = false;
        for (usize p = 0; p < points.size(); ++p) {
            if (seen[p] == 0)
                continue;
            const f32 t = std::hypot(pixel[p].x - dab.x, pixel[p].y - dab.y) / radius;
            if (t >= 1.0f || (on && (at[p] - middle).length() > reach))
                continue;
            strengthOf[p] = st.brushStrength * (1.0f - t * t * (3.0f - 2.0f * t));
            any = true;
        }
        for (u32 m = 0; any && m < st.points.pointOfVertex.size() && m < model.meshes.size(); ++m) {
            vertices.clear();
            strengths.clear();
            const std::vector<u32>& pointOf = st.points.pointOfVertex[m];
            for (u32 v = 0; v < pointOf.size(); ++v)
                if (pointOf[v] < strengthOf.size() && strengthOf[pointOf[v]] > 0.0f) {
                    vertices.push_back(v);
                    strengths.push_back(strengthOf[pointOf[v]]);
                }
            if (!vertices.empty())
                edit::PaintSoftness(model, strokeBody_, m, vertices, strengths, mode, value);
        }
    }
}

void SoftOverlay::EndStroke(edit::EditSession& session, bool commit) {
    if (!stroking_)
        return;
    stroking_ = false;
    const u32 model = session.ModelIndex();
    if (commit) {
        u32 unbaked = 0;
        if (session.Commit(edit::FinishSoftStroke(session.Document(), model, session.Profile(), strokeBody_,
                                                  std::move(strokeBefore_), &unbaked)))
            SayUnbaked(ctx_.app.Edit().Workshop().soft, unbaked);
    } else {
        edit::WritePhysics(session.Document(), strokeBefore_, model);
    }
    strokeBefore_ = {};
}

const std::vector<wem::SoftMeshPoints>& SoftOverlay::Chosen(edit::EditSession& session) {
    const Key key{session.Serial(), session.Generation(), session.SelectionSerial()};
    if (key == chosenKey_)
        return chosen_;
    chosenKey_ = key;
    chosen_.clear();
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    if (views == nullptr)
        return chosen_;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::ElementSelections& picks = session.ElementPicks();
    for (u32 m = 0; m < picks.meshes.size() && m < model.meshes.size(); ++m) {
        const edit::PreparedMesh* view = views->Of(m);
        if (view == nullptr || picks.meshes[m].polygons.Empty())
            continue;
        // The view's faces in the document's numbering, as the cloth reads them.
        const std::vector<u32> document = edit::DocumentFacesOf(*view);
        std::vector<u32> faces;
        for (const u32 face : picks.meshes[m].polygons.Items()) {
            if (document.empty())
                faces.push_back(face);
            else if (face < document.size() && document[face] != wem::kInvalidIndex)
                faces.push_back(document[face]);
        }
        wem::SoftMeshPoints part = wem::SoftPointsOfFaces(model, m, faces);
        if (!part.vertices.empty())
            chosen_.push_back(std::move(part));
    }
    return chosen_;
}

void SoftOverlay::ChooseFacesOf(edit::EditSession& session, const std::vector<std::vector<u32>>& faces, bool add) {
    elements_.CommandScope(session);
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    if (views == nullptr)
        return;
    edit::ElementSelections& picks = session.ElementPicksToChange();
    if (!add)
        picks.ClearAt(edit::MeshLevel::Polygon);
    for (u32 m = 0; m < faces.size(); ++m) {
        if (faces[m].empty() || views->Of(m) == nullptr)
            continue;
        edit::ElementSelections chosen;
        edit::ChooseFaces(chosen, *views, m, faces[m]);
        picks.Of(m).polygons.AddAll(chosen.Of(m).polygons.Items());
        picks.primaryMesh = m;
    }
}

void SoftOverlay::ChooseModel(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<u32> all(model.meshes.size());
    std::iota(all.begin(), all.end(), 0u);
    ChooseMeshes(session, all, false);
}

void SoftOverlay::ChooseMeshes(edit::EditSession& session, std::span<const u32> meshes, bool add) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<std::vector<u32>> faces(model.meshes.size());
    for (const u32 m : meshes) {
        if (m >= model.meshes.size())
            continue;
        faces[m].resize(model.meshes[m].faceSet().faceCount());
        std::iota(faces[m].begin(), faces[m].end(), 0u);
    }
    ChooseFacesOf(session, faces, add);
}

void SoftOverlay::LetMeshesGo(edit::EditSession& session, std::span<const u32> meshes) {
    elements_.CommandScope(session);
    edit::ElementSelections& picks = session.ElementPicksToChange();
    for (const u32 m : meshes)
        if (m < picks.meshes.size())
            picks.meshes[m].polygons.Clear();
}

std::vector<u8> SoftOverlay::Pickable(edit::EditSession& session) const {
    return elements_.PickableAt(session);
}

void SoftOverlay::ChooseMaterials(edit::EditSession& session, std::span<const u32> slots, bool on) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<std::vector<u32>> faces(model.meshes.size());
    for (u32 m = 0; m < model.meshes.size(); ++m)
        faces[m] = geom::FacesOfMaterials(model.meshes[m], slots).faces;
    if (on) {
        ChooseFacesOf(session, faces, true);
        return;
    }
    elements_.CommandScope(session);
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    if (views == nullptr)
        return;
    edit::ElementSelections& picks = session.ElementPicksToChange();
    for (u32 m = 0; m < faces.size() && m < picks.meshes.size(); ++m) {
        edit::ElementSelections gone;
        edit::ChooseFaces(gone, *views, m, faces[m]);
        std::vector<u32> left;
        std::set_difference(picks.meshes[m].polygons.Items().begin(), picks.meshes[m].polygons.Items().end(),
                            gone.Of(m).polygons.Items().begin(), gone.Of(m).polygons.Items().end(),
                            std::back_inserter(left));
        picks.meshes[m].polygons.SetAll(left);
    }
}

std::vector<u8> SoftOverlay::MaterialsChosen(edit::EditSession& session) const {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<u8> chosen(model.materialSlots.size(), 0);
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    if (views == nullptr)
        return chosen;
    const edit::ElementSelections& picks = session.ElementPicks();
    for (u32 s = 0; s < chosen.size(); ++s) {
        usize all = 0, held = 0;
        const u32 one[] = {s};
        for (u32 m = 0; m < model.meshes.size(); ++m) {
            edit::ElementSelections drawn;
            edit::ChooseFaces(drawn, *views, m, geom::FacesOfMaterials(model.meshes[m], one).faces);
            for (const u32 face : drawn.Of(m).polygons.Items()) {
                ++all;
                held += m < picks.meshes.size() && picks.meshes[m].polygons.Contains(face) ? 1 : 0;
            }
        }
        chosen[s] = held == 0 ? 0 : held < all ? 1 : 2;
    }
    return chosen;
}

void SoftOverlay::ChooseBones(edit::EditSession& session, std::span<const u32> bones, bool add) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<std::vector<u32>> faces(model.meshes.size());
    for (u32 m = 0; m < model.meshes.size(); ++m)
        faces[m] = wem::FacesByBone(model.meshes[m], bones);
    ChooseFacesOf(session, faces, add);
}

void SoftOverlay::ChooseSaved(edit::EditSession& session, const std::string& set, bool add) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::string layer = geom::selectionLayer(set);
    std::vector<std::vector<u32>> faces(model.meshes.size());
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        const std::span<const u8> byFace = mesh.attributes.get<u8>(layer, geom::Domain::Face);
        for (u32 f = 0; f < byFace.size(); ++f)
            if (byFace[f] != 0)
                faces[m].push_back(f);
        const std::span<const u8> byVertex = mesh.attributes.get<u8>(layer, geom::Domain::Vertex);
        if (!faces[m].empty() || byVertex.empty())
            continue;
        // A set of points: the faces they enclose.
        const geom::FaceSet& drawn = mesh.faceSet();
        std::size_t corner = 0;
        for (u32 f = 0; f < drawn.faceCount(); ++f) {
            bool all = drawn.faceValence[f] > 0;
            for (u32 k = 0; k < drawn.faceValence[f]; ++k) {
                const u32 v = drawn.cornerVertex[corner + k];
                all = all && v < byVertex.size() && byVertex[v] != 0;
            }
            corner += drawn.faceValence[f];
            if (all)
                faces[m].push_back(f);
        }
    }
    ChooseFacesOf(session, faces, add);
}

void SoftOverlay::Command(edit::EditSession& session, edit::ElementCommand command) {
    chooser_.Command(session, command);
}

void SoftOverlay::FrameRegion(f32 margin) {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    if (!session || !actor || session->ModelIndex() >= session->Document().models.size())
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    const std::vector<wem::SoftMeshPoints> region =
        soft.body != 0 ? edit::SoftRegionOfBody(model, soft.body) : Chosen(*session);
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    Vector3f lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    Vector3f hi = lo * -1.0f;
    for (const wem::SoftMeshPoints& part : region) {
        const std::span<const Vector3f> positions =
            model.meshes[part.mesh].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (const u32 v : part.vertices) {
            if (v >= positions.size())
                continue;
            const Vector3f q = transform_point(positions[v], toRender);
            lo = Vector3f{std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
            hi = Vector3f{std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
        }
    }
    if (lo.x <= hi.x) {
        const Vector3f around = (hi - lo) * margin;
        ui::FrameWorldBounds(app, lo - around, hi + around);
    }
}

void SoftOverlay::StepBack() {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (soft.placing)
        soft.placing = false;
    else if (soft.kicking)
        soft.kicking = false;
    else if (soft.lining)
        soft.lining = false;
    else if (soft.siting)
        soft.siting = false;
    else if (soft.site != kNone)
        soft.site = kNone;
    else if (soft.lump != kNone)
        soft.lump = kNone;
    else if (soft.painting)
        soft.painting = false;
    else
        soft.choosing = false;
}

} // namespace whiteout::flakes

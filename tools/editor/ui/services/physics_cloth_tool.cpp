#include "ui/services/physics_cloth_tool.h"

#include "app/viewer_app.h"
#include "edit/edit_session.h"
#include "edit/element_pick.h"
#include "edit/element_view.h"
#include "edit/select_combine.h"
#include "imgui_theme.h"
#include "ui/services/element_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr ImU32 kBrushRing = IM_COL32(240, 240, 240, 200);

/// The view of mesh @p m the levels pick in, or null.
const wem::Mesh* ViewOf(const edit::EditSession& session, const edit::ElementViews& views, u32 m) {
    const edit::PreparedMesh* view = views.Of(m);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    return view != nullptr && m < model.meshes.size() ? &view->View(model, m) : nullptr;
}

} // namespace

ClothFaceTool::ClothFaceTool(UiContext& ctx, ElementOverlay& elements) : ctx_(ctx), elements_(elements) {}

bool ClothFaceTool::Run(edit::EditSession& session, bool blocked, bool wholeMeshes) {
    const edit::ElementScope scope = elements_.UvScope(session);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const bool over = !blocked && ImGui::IsMousePosValid();
    const std::vector<edit::PickTarget> targets = elements_.UvTargets(session);
    const edit::PickView pick = elements_.UvPickViewAt(mouse);
    edit::PhysicsViewOptions& view = session.PhysicsView();

    // One gesture into every mesh: Replace empties every mesh's polygons once,
    // and each mesh's share then goes in as an Add (the Mesh levels' rule).
    const auto combine = [&](edit::SelectCombine how, u32 mesh, const std::vector<u32>& faces, bool clearFirst) {
        edit::ElementSelections& picks = session.ElementPicksToChange();
        if (clearFirst && how == edit::SelectCombine::Replace)
            picks.ClearAt(edit::MeshLevel::Polygon);
        if (mesh == wem::kInvalidIndex)
            return;
        if (edit::CombineElements(picks.Of(mesh), edit::MeshLevel::Polygon,
                                  clearFirst ? edit::PerMeshCombine(how) : how, faces)) {
            picks.primaryMesh = mesh;
            picks.primaryElement = faces.empty() ? wem::kInvalidIndex : faces.front();
        }
    };

    // What a pick that caught @p faces of @p mesh takes: them, or every face
    // the mesh has. One thing either way, so a toggle never leaves half a mesh.
    const auto taken = [&](u32 mesh, const std::vector<u32>& faces) -> const std::vector<u32>& {
        if (!wholeMeshes || faces.empty())
            return faces;
        const edit::SessionKey key = edit::AtGeneration(session);
        if (wholeMesh_ != mesh || wholeFor_.Stale(key)) {
            wholeMesh_ = mesh;
            wholeFor_.Mark(key);
            whole_.clear();
            const edit::PreparedMesh* prepared = scope.views.Of(mesh);
            if (const wem::Mesh* shown = ViewOf(session, scope.views, mesh); shown && prepared) {
                edit::ElementSelection all;
                edit::RunElementCommand(all, edit::MeshLevel::Polygon, edit::ElementCommand::All, *shown,
                                        prepared->points);
                whole_ = all.polygons.Items();
            }
        }
        return whole_;
    };

    // The hover: the face a click would take, or the mesh, which the caller
    // lights whole.
    hoverMesh_ = ~0u;
    hover_.clear();
    const edit::ElementPick under = over ? edit::PickPolygon(targets, pick) : edit::ElementPick{};
    if (under.Hit() && !drag_.Pressing() && (wholeMeshes || !view.faceBrush)) {
        hoverMesh_ = under.mesh;
        if (!wholeMeshes)
            hover_ = {under.element};
    }

    if (view.faceBrush && !wholeMeshes) {
        // Paint faces in, or out with Ctrl, under a ring the size of the pin
        // brush's (Skin's brush select).
        const f32 radius = view.brushPixels * ImGuiDpiScale();
        if (ImGui::IsMousePosValid())
            ImGui::GetForegroundDrawList()->AddCircle(mouse, radius, kBrushRing, 32, 1.5f);
        if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            brushing_ = true;
        if (brushing_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
            brushing_ = false;
        if (brushing_ && ImGui::IsMousePosValid()) {
            std::vector<ImVec2> ring;
            for (u32 k = 0; k < 16; ++k) {
                const f32 a = 6.2831853f * static_cast<f32>(k) / 16.0f;
                ring.push_back(ImVec2(mouse.x + std::cos(a) * radius, mouse.y + std::sin(a) * radius));
            }
            const edit::SelectCombine how = io.KeyCtrl ? edit::SelectCombine::Remove : edit::SelectCombine::Add;
            for (const edit::ElementRegion& region :
                 edit::PickElementsInPolygon(targets, pick, edit::MeshLevel::Polygon, elements_.UvNdc(ring)))
                combine(how, region.mesh, region.elements, false);
        }
        Publish(session);
        return over || brushing_;
    }

    if (!wholeMeshes && over && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && under.Hit()) {
        // A double-click: the connected part, as the Polygon level's.
        const edit::PreparedMesh* prepared = scope.views.Of(under.mesh);
        if (const wem::Mesh* mesh = ViewOf(session, scope.views, under.mesh); mesh && prepared)
            combine(edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::DoubleClick), under.mesh,
                    edit::ElementsOfDoubleClick(edit::MeshLevel::Polygon, under.element, *mesh, prepared->points),
                    true);
        drag_.Cancel();
        Publish(session);
        return true;
    }
    if (!drag_.Pressing() && over && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        drag_.Press(mouse);
    const ui::DragSelect::Step step = drag_.Track(mouse, ImGui::IsMouseDown(ImGuiMouseButton_Left),
                                                  session.ElementToolState().lasso, ImGui::GetBackgroundDrawList());
    if (step == ui::DragSelect::Step::Drag) {
        const edit::SelectCombine how = edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag);
        combine(how, wem::kInvalidIndex, {}, true);
        // Whole meshes are caught behind one another too, as the Fracture's
        // marquee catches them: a drag is how the view takes what another hides.
        edit::PickView reach = pick;
        reach.through = reach.through || wholeMeshes;
        for (const edit::ElementRegion& region : edit::PickElementsInPolygon(
                 targets, reach, edit::MeshLevel::Polygon, elements_.UvNdc(drag_.Polygon())))
            combine(how, region.mesh, taken(region.mesh, region.elements), false);
    } else if (step == ui::DragSelect::Step::Click) {
        const std::vector<u32> one = under.Hit() ? std::vector<u32>{under.element} : std::vector<u32>{};
        combine(edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Click), under.mesh,
                taken(under.mesh, one), true);
    }
    (void)model;
    Publish(session);
    return over || drag_.Pressing();
}

void ClothFaceTool::Publish(edit::EditSession& session) {
    const edit::ElementSelections& picks = session.ElementPicks();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<std::vector<u32>> selected(model.meshes.size());
    for (u32 m = 0; m < selected.size() && m < picks.meshes.size(); ++m)
        selected[m] = picks.meshes[m].polygons.Items();
    elements_.PublishUv(session, edit::MeshLevel::Polygon, selected, {}, session.SelectionSerial(), hoverMesh_,
                        hover_, edit::MeshLevel::Polygon);
}

const edit::ChosenFaces& ClothFaceTool::Chosen(edit::EditSession& session) {
    const Key key{session.Serial(), session.Generation(), session.SelectionSerial(), {}};
    if (key == chosenKey_)
        return chosen_;
    chosenKey_ = key;
    chosen_ = {};
    if (const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>())
        chosen_ = edit::ChosenFacesOf(session.Document().models[session.ModelIndex()], session.ElementPicks(), *views);
    return chosen_;
}

wem::ClothRecipe ClothFaceTool::Recipe(edit::EditSession& session) {
    const edit::ChosenFaces& chosen = Chosen(session);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    wem::ClothRecipe recipe = view.clothForm;
    // Faces… keeps the cloth's own name and what it was made with.
    if (const wem::Cloth* cloth = view.clothFaces != 0 ? model.physics.cloth(view.clothFaces) : nullptr;
        cloth && cloth->recipe) {
        recipe.name = cloth->recipe->name;
        recipe.pinsByHand = cloth->recipe->pinsByHand;
        recipe.bakeInto = cloth->recipe->bakeInto;
        return recipe;
    }
    const wem::ClothRecipe fresh =
        wem::DefaultClothRecipe(model, chosen.mesh, chosen.faces);
    recipe.name = fresh.name;
    if (recipe.bones.empty())
        recipe.bones = fresh.bones;
    recipe.bakeInto = recipe.bones.empty() ? wem::ClothBakeInto::FullDetail : wem::ClothBakeInto::Bones;
    return recipe;
}

const wem::ClothPreview& ClothFaceTool::Preview(edit::EditSession& session) {
    const edit::ChosenFaces& chosen = Chosen(session);
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    std::vector<u8> form = wem::ReflectBytes(view.clothForm);
    form.insert(form.end(), reinterpret_cast<const u8*>(view.clothCageFaces.data()),
                reinterpret_cast<const u8*>(view.clothCageFaces.data() + view.clothCageFaces.size()));
    const Key key{session.Serial(), session.Generation(), session.SelectionSerial(), std::move(form)};
    if (key == previewKey_)
        return preview_;
    previewKey_ = key;
    preview_ = {};
    if (!chosen.empty() && !chosen.split)
        preview_ = wem::PreviewCloth(session.Document().models[session.ModelIndex()], chosen.mesh, chosen.faces,
                                     Recipe(session),
                                     view.clothCageMesh == chosen.mesh ? std::span<const u32>(view.clothCageFaces)
                                                                       : std::span<const u32>());
    return preview_;
}

void ClothFaceTool::ByBone(edit::EditSession& session, std::span<const u32> bones, bool add) {
    elements_.CommandScope(session);
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    if (!views || bones.empty())
        return;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::ElementSelections& picks = session.ElementPicksToChange();
    // A cloth is one mesh's: the one the bones carry most, or, adding, the one
    // already chosen.
    const u32 chosenMesh = add && picks.primaryMesh < picks.meshes.size() &&
                                   !picks.meshes[picks.primaryMesh].polygons.Empty()
                               ? picks.primaryMesh
                               : wem::kInvalidIndex;
    const edit::BoneFaces found = edit::FacesOfBones(model, bones, chosenMesh);
    if (found.faces.empty() || views->Of(found.mesh) == nullptr)
        return;
    if (!add)
        picks.ClearAt(edit::MeshLevel::Polygon);
    edit::ElementSelections chosen;
    edit::ChooseFaces(chosen, *views, found.mesh, found.faces);
    picks.Of(found.mesh).polygons.AddAll(chosen.Of(found.mesh).polygons.Items());
    picks.primaryMesh = found.mesh;
}

void ClothFaceTool::Command(edit::EditSession& session, edit::ElementCommand command) {
    elements_.CommandScope(session);
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    if (!views)
        return;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::ElementSelections& picks = session.ElementPicksToChange();
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const edit::PreparedMesh* prepared = views->Of(m);
        const wem::Mesh* mesh = ViewOf(session, *views, m);
        if (!prepared || !mesh)
            continue;
        // Grow, Shrink and Linked act where something is chosen; the rest everywhere.
        const bool needsChoice = command == edit::ElementCommand::Grow || command == edit::ElementCommand::Shrink ||
                                 command == edit::ElementCommand::Linked;
        if (needsChoice && (m >= picks.meshes.size() || picks.meshes[m].polygons.Empty()))
            continue;
        edit::RunElementCommand(picks.Of(m), edit::MeshLevel::Polygon, command, *mesh, prepared->points,
                                session.ElementToolState().linkStops);
    }
}

void ClothFaceTool::ChooseCloth(edit::EditSession& session, u32 cloth) {
    elements_.CommandScope(session);
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::Cloth* record = model.physics.cloth(cloth);
    if (!views || !record)
        return;
    edit::ElementSelections& picks = session.ElementPicksToChange();
    picks.ClearAt(edit::MeshLevel::Polygon);
    const std::vector<u32> faces = wem::ClothFaces(model, *record);
    edit::ChooseFaces(picks, *views, record->cage.mesh, faces);
}

} // namespace whiteout::flakes

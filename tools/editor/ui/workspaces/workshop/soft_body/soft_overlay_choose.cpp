// What the Soft Body tool softens: the meshes, faces, materials, bones and saved
// sets chosen, and what is let go of.

#include "ui/workspaces/workshop/soft_body/soft_overlay.h"

#include "documents/playback_controller.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/element_view.h"
#include "edit/physics_cloth.h"
#include "edit/soft_edits.h"
#include "imgui_theme.h"
#include "localization.h"
#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/services/element_overlay.h"

#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/physics/cloth_cage.h>
#include <whiteout/models/wem/physics/soft_fields.h>
#include <whiteout/models/wem/physics/soft_step.h>

#include <numeric>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

} // namespace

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

} // namespace whiteout::flakes

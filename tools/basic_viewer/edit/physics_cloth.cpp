#include "edit/physics_cloth.h"

#include "edit/element_selection.h"
#include "edit/element_view.h"

#include <algorithm>

namespace whiteout::flakes::edit {

namespace {

/// Whether a split of @p mesh's sections would carry a section's channels,
/// whose sub-tracks live in the clips.
bool KeyedSections(const wem::Model& model, u32 mesh) {
    return std::any_of(model.animChannels.channels.begin(), model.animChannels.channels.end(),
                       [&](const wem::AnimChannel& channel) {
                           return channel.target.kind == wem::TrackTarget::Kind::Section &&
                                  channel.target.mesh == mesh;
                       });
}

/// The document face each prepared face of @p view stands for: the weld
/// drops no face, so its report's `faceOf` is inverted.
std::vector<u32> DocumentFacesOf(const PreparedMesh& view) {
    const std::vector<u32>& faceOf = view.report.faceOf;
    std::vector<u32> document(faceOf.size(), wem::kInvalidIndex);
    for (u32 d = 0; d < faceOf.size(); ++d)
        if (faceOf[d] < document.size())
            document[faceOf[d]] = d;
    return document;
}

/// Runs @p verb on the document, journalled with the meshes whole and, when
/// @p clips, the model's clips; a refused verb leaves the document as it was.
template <class Verb>
PhysicsEdit Journalled(wem::Document& document, u32 model, bool clips, Verb verb) {
    PhysicsState before = CapturePhysics(document, model, false, true, clips);
    if (!verb()) {
        WritePhysics(document, before, model);
        return {};
    }
    return FinishPhysics(document, model, std::move(before));
}

} // namespace

ChosenFaces ChosenFacesOf(const wem::Model& model, const ElementSelections& picks, const ElementViews& views) {
    ChosenFaces chosen;
    u32 with = 0;
    for (u32 m = 0; m < picks.meshes.size() && m < model.meshes.size(); ++m)
        with += picks.meshes[m].polygons.Empty() ? 0u : 1u;
    chosen.split = with > 1;
    u32 mesh = picks.primaryMesh;
    if (mesh >= picks.meshes.size() || picks.meshes[mesh].polygons.Empty()) {
        mesh = wem::kInvalidIndex;
        for (u32 m = 0; m < picks.meshes.size() && m < model.meshes.size() && mesh == wem::kInvalidIndex; ++m)
            if (!picks.meshes[m].polygons.Empty())
                mesh = m;
    }
    const PreparedMesh* view = views.Of(mesh);
    if (mesh == wem::kInvalidIndex || view == nullptr)
        return chosen;
    chosen.mesh = mesh;
    const std::vector<u32> document = DocumentFacesOf(*view);
    for (const u32 face : picks.meshes[mesh].polygons.Items()) {
        if (document.empty())
            chosen.faces.push_back(face);
        else if (face < document.size() && document[face] != wem::kInvalidIndex)
            chosen.faces.push_back(document[face]);
    }
    std::sort(chosen.faces.begin(), chosen.faces.end());
    return chosen;
}

void ChooseFaces(ElementSelections& picks, const ElementViews& views, u32 mesh, std::span<const u32> faces) {
    const PreparedMesh* view = views.Of(mesh);
    if (view == nullptr)
        return;
    const std::vector<u32>& faceOf = view->report.faceOf;
    std::vector<u32> prepared;
    for (const u32 face : faces)
        prepared.push_back(faceOf.empty() ? face : face < faceOf.size() ? faceOf[face] : wem::kInvalidIndex);
    std::erase(prepared, wem::kInvalidIndex);
    std::sort(prepared.begin(), prepared.end());
    picks.Of(mesh).polygons.SetAll(prepared);
    picks.primaryMesh = mesh;
}

const char* CanMakeClothFrom(const wem::Document& document, u32 model, const ChosenFaces& faces) {
    if (faces.split)
        return "physics.cloth.why.meshes";
    return wem::CanMakeClothFromFaces(document, model, faces.mesh, faces.faces);
}

PhysicsEdit MakeClothFrom(wem::Document& document, u32 model, const ChosenFaces& faces,
                          const wem::ClothRecipe& recipe, std::vector<u32>* made, std::span<const u32> cageFaces) {
    if (CanMakeClothFrom(document, model, faces) != nullptr)
        return {};
    return Journalled(document, model, KeyedSections(document.models[model], faces.mesh), [&] {
        wem::Diagnostics ignored;
        const u32 id =
            wem::MakeClothFromFaces(document, model, faces.mesh, faces.faces, recipe, ignored, cageFaces);
        if (id != 0 && made)
            made->push_back(id);
        return id != 0;
    });
}

PhysicsEdit RemakeCloth(wem::Document& document, u32 model, u32 cloth, const wem::ClothRecipe& recipe,
                        const ChosenFaces* faces) {
    if (model >= document.models.size())
        return {};
    const wem::Model& owner = document.models[model];
    const wem::Cloth* record = owner.physics.cloth(cloth);
    if (record == nullptr || (faces != nullptr && (faces->split || faces->mesh != record->cage.mesh)))
        return {};
    const std::vector<u32> own = faces != nullptr ? faces->faces : wem::ClothFaces(owner, *record);
    return Journalled(document, model, KeyedSections(owner, record->cage.mesh), [&] {
        wem::Diagnostics ignored;
        return wem::RemakeCloth(document, model, cloth, own, recipe, ignored);
    });
}

PhysicsEdit DeleteCloth(wem::Document& document, u32 model, u32 cloth) {
    if (model >= document.models.size() || document.models[model].physics.cloth(cloth) == nullptr)
        return {};
    const u32 mesh = document.models[model].physics.cloth(cloth)->cage.mesh;
    return Journalled(document, model, KeyedSections(document.models[model], mesh), [&] {
        wem::Diagnostics ignored;
        return wem::DeleteCloth(document, model, cloth, ignored);
    });
}

PhysicsEdit SetShapeCollider(wem::Document& document, u32 model, u32 body, u32 shape, bool on) {
    if (model >= document.models.size())
        return {};
    wem::PhysicsSet& physics = document.models[model].physics;
    const wem::PhysicsBody* found = physics.body(body);
    if (found == nullptr || shape >= found->shapes.size() || !wem::CollidesCloth(found->shapes[shape]) ||
        (wem::ShapeCollider(physics, body, shape) != nullptr) == on)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    if (on) {
        wem::ClothCollider collider = wem::ColliderOfShape(*found, shape);
        collider.id = physics.allocateId();
        for (wem::Cloth& cloth : physics.cloths)
            cloth.colliders.push_back(collider.id);
        physics.colliders.push_back(collider);
    } else {
        const u32 id = wem::ShapeCollider(physics, body, shape)->id;
        std::erase_if(physics.colliders, [id](const wem::ClothCollider& collider) { return collider.id == id; });
        for (wem::Cloth& cloth : physics.cloths)
            std::erase(cloth.colliders, id);
    }
    return FinishPhysics(document, model, std::move(before));
}

} // namespace whiteout::flakes::edit

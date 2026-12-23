#include "edit/physics_cloth.h"

#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/physics_select.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/physics/switches.h>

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

std::vector<u32> DocumentFacesOf(const PreparedMesh& view) {
    const std::vector<u32>& faceOf = view.report.faceOf;
    std::vector<u32> document(faceOf.size(), wem::kInvalidIndex);
    for (u32 d = 0; d < faceOf.size(); ++d)
        if (faceOf[d] < document.size())
            document[faceOf[d]] = d;
    return document;
}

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
    // A soft body's points are its lumps' to move (`CanMakeSoft` refuses a
    // cloth's the same way).
    if (model < document.models.size() && faces.mesh < document.models[model].meshes.size()) {
        const wem::Mesh& mesh = document.models[model].meshes[faces.mesh];
        const std::span<const u32> soft = mesh.attributes.get<u32>(wem::geom::names::kSoftBody, wem::geom::Domain::Vertex);
        if (!soft.empty()) {
            const wem::geom::FaceSet& set = mesh.faceSet();
            std::vector<usize> first(set.faceCount() + 1, 0);
            for (usize f = 0; f < set.faceCount(); ++f)
                first[f + 1] = first[f] + set.faceValence[f];
            for (const u32 face : faces.faces)
                for (usize c = face < set.faceCount() ? first[face] : 0; face < set.faceCount() && c < first[face + 1]; ++c)
                    if (set.cornerVertex[c] < soft.size() && soft[set.cornerVertex[c]] != 0)
                        return "physics.refused.soft_section";
        }
    }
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

namespace {

/// @p to given @p edited's field where that is not @p was's.
template <class T, class F>
void Spread(T& to, const T& was, const T& edited, F T::*field) {
    if (!(edited.*field == was.*field))
        to.*field = edited.*field;
}

/// @p to given what @p edited's list has more and less than @p was's.
void SpreadList(std::vector<u32>& to, const std::vector<u32>& was, const std::vector<u32>& edited) {
    const auto in = [](const std::vector<u32>& list, u32 item) {
        return std::find(list.begin(), list.end(), item) != list.end();
    };
    for (const u32 item : edited)
        if (!in(was, item) && !in(to, item))
            to.push_back(item);
    std::erase_if(to, [&](u32 item) { return in(was, item) && !in(edited, item); });
}

} // namespace

std::vector<wem::Cloth> SpreadCloth(const wem::Document& document, u32 model, std::span<const u32> ids,
                                    const wem::Cloth& edited) {
    if (model >= document.models.size())
        return {};
    const wem::PhysicsSet& physics = document.models[model].physics;
    const wem::Cloth* was = physics.cloth(edited.id);
    if (was == nullptr)
        return {};
    std::vector<wem::Cloth> out{edited};
    for (const u32 id : ids) {
        const wem::Cloth* other = physics.cloth(id);
        if (other == nullptr || id == edited.id)
            continue;
        wem::Cloth to = *other;
        using C = wem::Cloth;
        Spread(to, *was, edited, &C::active);
        for (f32 C::*field : {&C::density, &C::damping, &C::friction, &C::stretchStiffness, &C::bendStiffness,
                              &C::gravityScale})
            Spread(to, *was, edited, field);
        for (f32 Vector3f::*axis : {&Vector3f::x, &Vector3f::y, &Vector3f::z})
            Spread(to.wind, was->wind, edited.wind, axis);
        SpreadList(to.colliders, was->colliders, edited.colliders);
        if (to.sc2 && was->sc2 && edited.sc2) {
            using S = wem::Sc2ClothParams;
            for (f32 S::*field : {&S::tracking, &S::horizontalStiffness, &S::shearStiffness, &S::explosionScale,
                                  &S::windScale, &S::dragFactor, &S::liftFactor, &S::sphereStiffness, &S::skinOffset,
                                  &S::skinExponent, &S::skinStiffness})
                Spread(*to.sc2, *was->sc2, *edited.sc2, field);
            Spread(*to.sc2, *was->sc2, *edited.sc2, &S::flatten);
            Spread(*to.sc2, *was->sc2, *edited.sc2, &S::useSkinCollision);
        }
        if (to.recipe && was->recipe && edited.recipe) {
            using R = wem::ClothRecipe;
            SpreadList(to.recipe->bones, was->recipe->bones, edited.recipe->bones);
            Spread(*to.recipe, *was->recipe, *edited.recipe, &R::threshold);
            Spread(*to.recipe, *was->recipe, *edited.recipe, &R::cage);
            Spread(*to.recipe, *was->recipe, *edited.recipe, &R::particles);
            Spread(*to.recipe, *was->recipe, *edited.recipe, &R::reach);
            Spread(*to.recipe, *was->recipe, *edited.recipe, &R::bakeInto);
        }
        out.push_back(std::move(to));
    }
    return out;
}

std::vector<wem::ClothCollider> SpreadCollider(const wem::Document& document, u32 model, std::span<const u32> ids,
                                               const wem::ClothCollider& edited) {
    if (model >= document.models.size())
        return {};
    const wem::PhysicsSet& physics = document.models[model].physics;
    const wem::ClothCollider* was = physics.collider(edited.id);
    if (was == nullptr)
        return {};
    std::vector<wem::ClothCollider> out{edited};
    for (const u32 id : ids) {
        const wem::ClothCollider* other = physics.collider(id);
        if (other == nullptr || id == edited.id || other->body != 0)
            continue;
        wem::ClothCollider to = *other;
        Spread(to, *was, edited, &wem::ClothCollider::kind);
        Spread(to, *was, edited, &wem::ClothCollider::radius);
        Spread(to, *was, edited, &wem::ClothCollider::length);
        out.push_back(to);
    }
    return out;
}

PhysicsEdit SetCloths(wem::Document& document, u32 model, std::span<const wem::Cloth> cloths) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    for (const wem::Cloth& value : cloths)
        for (wem::Cloth& record : document.models[model].physics.cloths)
            if (record.id == value.id)
                record = value;
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit SetColliders(wem::Document& document, u32 model, std::span<const wem::ClothCollider> colliders) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    for (const wem::ClothCollider& value : colliders)
        for (wem::ClothCollider& record : document.models[model].physics.colliders)
            if (record.id == value.id)
                record = value;
    return FinishPhysics(document, model, std::move(before));
}

ClothRows ClothRowsOf(const wem::Cloth& cloth) {
    const bool recipe = cloth.recipe.has_value();
    return {recipe, recipe, recipe, recipe, recipe, recipe, recipe, recipe};
}

ClothCounts ClothCountsOf(const wem::Model& model, const wem::Cloth& cloth) {
    ClothCounts counts;
    counts.faces = static_cast<u32>(wem::ClothFaces(model, cloth).size());
    const std::vector<u8> cage = CageVertices(model, cloth);
    const auto movable = cloth.cage.mesh < model.meshes.size()
                             ? model.meshes[cloth.cage.mesh].attributes.get<u8>(wem::geom::names::kClothMovable,
                                                                                wem::geom::Domain::Vertex)
                             : std::span<const u8>{};
    for (u32 v = 0; v < cage.size(); ++v) {
        counts.particles += cage[v];
        counts.pinned += cage[v] != 0 && (v >= movable.size() || movable[v] == 0) ? 1 : 0;
    }
    if (cloth.recipe)
        if (const std::vector<u32> roots = wem::ClothBoneRoots(model.nodes, cloth.recipe->bones);
            !roots.empty() && roots.front() < model.nodes.size())
            counts.hangsFrom = model.nodes.nodes[roots.front()].parent;
    return counts;
}

std::vector<u32> ClipsKeyingActive(const wem::Document& document, u32 model, u32 cloth) {
    std::vector<u32> clips;
    if (model >= document.models.size())
        return clips;
    const u32 channel = wem::FindPhysicsChannel(document.models[model], cloth, wem::Channel::ClothActive);
    if (channel == wem::kInvalidIndex)
        return clips;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model)
            if (const wem::SubTrack* track = wem::FindSubTrack(document.clips[c], channel);
                track != nullptr && !track->times.empty())
                clips.push_back(c);
    return clips;
}

std::vector<u32> BonesOfClick(const wem::Model& model, u32 bone, bool chain) {
    if (!chain)
        return bone < model.nodes.size() ? std::vector<u32>{bone} : std::vector<u32>{};
    std::vector<u32> bones;
    for (const PhysicsPick& pick : ChainOf(model, {PhysicsPick::Kind::Bone, bone}))
        bones.push_back(pick.id);
    return bones;
}

BoneFaces FacesOfBones(const wem::Model& model, std::span<const u32> bones, u32 within) {
    BoneFaces out;
    if (bones.empty())
        return out;
    if (within < model.meshes.size())
        if (std::vector<u32> faces = wem::FacesByBone(model.meshes[within], bones); !faces.empty())
            return {within, std::move(faces)};
    for (u32 m = 0; m < model.meshes.size(); ++m)
        if (std::vector<u32> faces = wem::FacesByBone(model.meshes[m], bones); faces.size() > out.faces.size())
            out = {m, std::move(faces)};
    return out;
}

PhysicsEdit PinsByRule(wem::Document& document, u32 model, u32 cloth) {
    const wem::Cloth* found = model < document.models.size() ? document.models[model].physics.cloth(cloth) : nullptr;
    if (found == nullptr || !found->recipe)
        return {};
    wem::ClothRecipe recipe = *found->recipe;
    recipe.pinsByHand = false;
    return RemakeCloth(document, model, cloth, recipe);
}

PhysicsEdit RenameCloth(wem::Document& document, u32 model, u32 cloth, const std::string& name) {
    const wem::Cloth* found = model < document.models.size() ? document.models[model].physics.cloth(cloth) : nullptr;
    if (found == nullptr || !found->recipe || name.empty() || found->recipe->name == name)
        return {};
    wem::Cloth renamed = *found;
    renamed.recipe->name = name;
    return SetCloth(document, model, renamed);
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
        for (wem::SoftBody& soft : physics.soft)
            soft.colliders.push_back(collider.id);
        physics.colliders.push_back(collider);
    } else {
        const u32 id = wem::ShapeCollider(physics, body, shape)->id;
        std::erase_if(physics.colliders, [id](const wem::ClothCollider& collider) { return collider.id == id; });
        for (wem::Cloth& cloth : physics.cloths)
            std::erase(cloth.colliders, id);
        for (wem::SoftBody& soft : physics.soft)
            std::erase(soft.colliders, id);
    }
    return FinishPhysics(document, model, std::move(before));
}

} // namespace whiteout::flakes::edit

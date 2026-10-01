#include "wmo_camera.h"

#include "io/wow/wmo_model_adapter.h"
#include "renderer/model/model_instance.h"
#include "wmo_surface_table.h"

#include <algorithm>
#include <cmath>
#include <typeinfo>
#include <vector>

namespace whiteout::flakes::renderer::profiles::wow {

namespace wmo = ::whiteout::models::wow::wmo;

namespace {

// Only a `.wmo` source's actor is given this table (ModelLoader), so its type
// alone says which actors are placements; this runs over every actor a frame.
WmoSurfaceTable* WmoTableOf(model::Actor& a) {
    auto* t = a.render.surfaceTable.get();
    return t && typeid(*t) == typeid(WmoSurfaceTable) ? static_cast<WmoSurfaceTable*>(t) : nullptr;
}

Vector3f Unit(const wmo::Color& c) {
    return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f};
}

} // namespace

WowCameraWmo LocateWowCamera(model::ActorManager::Map& actors, const Vector3f& eye,
                             f32 unitsPerYard) {
    // Handle order, so which placement wins a tie does not follow the hash.
    std::vector<u32> handles;
    handles.reserve(actors.size());
    for (const auto& [h, a] : actors)
        handles.push_back(h);
    std::sort(handles.begin(), handles.end());

    // One nearest hit across every placement, as the client's slot is shared.
    struct Best {
        model::Actor* actor = nullptr;
        wmo::CameraLocation location;
        Vector3f eye;
    } best;
    f32 bestT = 1.0f;
    for (u32 h : handles) {
        model::Actor& a = *actors.at(h);
        WmoSurfaceTable* table = WmoTableOf(a);
        if (!table)
            continue;
        table->SetCameraAmbient(std::nullopt);
        table->SetInteriorFogSlot(false);
        if (a.parentVisibility <= 0.0f)
            continue;
        const auto source = std::static_pointer_cast<io::WmoModelAdapter>(a.animation.Source());
        const Matrix44f world = a.ScaledWorldTransform();
        const Matrix44f toLocal = Matrix44f::inverse(world);
        const Vector3f eyeLocal = whiteout::transform_point(eye, toLocal);
        const Vector3f below =
            whiteout::transform_point({eye.x, eye.y, eye.z - 10000.0f * unitsPerYard}, toLocal);
        const Vector3f x = whiteout::transform_normal({1.0f, 0.0f, 0.0f}, world);
        const f32 yardsPerUnit = std::sqrt(x.x * x.x + x.y * x.y + x.z * x.z) / unitsPerYard;
        const wmo::CameraLocation at =
            wmo::locateCamera(source->SourceModel(), eyeLocal, below, yardsPerUnit, bestT);
        if (at.hit) {
            bestT = at.t;
            best = {&a, at, eyeLocal};
        }
    }

    WowCameraWmo out;
    if (!best.actor || !best.location.inside)
        return out;
    model::Actor& a = *best.actor;
    WmoSurfaceTable* table = WmoTableOf(a);
    const auto source = std::static_pointer_cast<io::WmoModelAdapter>(a.animation.Source());
    const wmo::Model& model = source->SourceModel();
    const std::vector<u16>& sets = table->DoodadSets();

    out.actor = a.handle;
    out.location = best.location;
    for (const u16 g : best.location.groups) {
        if (g < model.groups.size() && model.groups[g] && !(model.groups[g]->header.flags & 0x48u))
            out.inInterior = true;
        if (g < model.root.groups.size() && !(model.root.groups[g].flags & 0x40u))
            table->SetInteriorFogSlot(true);
    }
    out.portalDistance = wmo::exteriorPortalDistance(model, best.location, best.eye);
    const u32 first = best.location.groups[0];
    const auto ambient = wmo::cameraAmbientColors(model, first, best.eye, sets, out.portalDistance);
    table->SetCameraAmbient(
        std::array<Vector3f, 3>{Unit(ambient[0]), Unit(ambient[1]), Unit(ambient[2])});
    out.fog = wmo::cameraFog(model, first, best.eye, sets);
    return out;
}

void StepWmoLod(model::ActorManager::Map& actors, const Vector3f& eye, const WowCameraWmo& camera) {
    for (auto& [handle, actor] : actors) {
        WmoSurfaceTable* table = actor ? WmoTableOf(*actor) : nullptr;
        if (!table)
            continue;
        WmoSurfaceTable::LodState& lod = table->Lod();
        const bool inside = camera.location.inside && handle == camera.actor;
        // A placement's uniqueId is 0 here: frames 0, 4, 8, ...
        const bool due = inside || (lod.frame & 3u) == 0;
        ++lod.frame;
        if (lod.started && !due)
            continue;
        const auto source =
            std::static_pointer_cast<io::WmoModelAdapter>(actor->animation.Source());
        const wmo::Model& model = source->SourceModel();
        const Vector3f local =
            whiteout::transform_point(eye, Matrix44f::inverse(actor->ScaledWorldTransform()));
        const wmo::LodTargets targets =
            wmo::lodTargets(model, lod.context, local, inside, kWowHorizonDistance);
        lod.sdfd = targets.sdfd;
        lod.cameraInside = inside;
        if (!lod.started) {
            lod.current = targets.target;
            lod.wmoLod = targets.wmoLod;
            lod.started = true;
            continue;
        }
        bool all = true;
        for (u32 g = 0; g < targets.target.size() && g < lod.current.size(); ++g) {
            const u32 t = targets.target[g];
            if (t == lod.current[g])
                continue;
            // A placeholder switches at once; a level's own object once its
            // file is in, so a missing file keeps the group where it was.
            const bool placeholder = !wmo::lodHasObject(model.root, lod.context, g, t);
            bool loaded = false;
            if (t == 0)
                loaded = g < model.groups.size() && model.groups[g].has_value();
            else if (t - 1 < model.lodGroups.size())
                loaded = g < model.lodGroups[t - 1].size() && model.lodGroups[t - 1][g].has_value();
            if (placeholder || loaded)
                lod.current[g] = t;
            else
                all = false;
        }
        if (all)
            lod.wmoLod = targets.wmoLod;
    }
}

WowWmoFogView WmoFogViewOf(const WowCameraWmo& camera) {
    WowWmoFogView v;
    v.inInterior = camera.inInterior;
    if (!camera.fog)
        return v;
    const auto pack = [](const wmo::Color& c) {
        return static_cast<u32>(c.b) | static_cast<u32>(c.g) << 8 | static_cast<u32>(c.r) << 16 |
               static_cast<u32>(c.a) << 24;
    };
    const wmo::Fog& f = *camera.fog;
    v.valid = true;
    v.portalDistance = camera.portalDistance;
    v.flags = f.flags;
    v.end = f.fog.end;
    v.startScalar = f.fog.startScalar;
    v.color = pack(f.fog.color);
    v.underwaterEnd = f.underwater.end;
    v.underwaterStartScalar = f.underwater.startScalar;
    v.underwaterColor = pack(f.underwater.color);
    return v;
}

} // namespace whiteout::flakes::renderer::profiles::wow

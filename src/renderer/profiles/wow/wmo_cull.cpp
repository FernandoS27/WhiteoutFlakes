#include "wmo_cull.h"

#include "io/wow/wmo_model_adapter.h"
#include "renderer/model/model_instance.h"
#include "wmo_surface_table.h"

#include <whiteout/models/wow/wmo/cull.h>

#include <algorithm>
#include <cmath>
#include <cstring>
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

// @p m (row vectors) with its output taken from renderer units to yards.
Matrix44f YardsOut(const Matrix44f& m, f32 unitsPerYard) {
    Matrix44f r = m;
    for (u32 i = 0; i < 4; ++i)
        for (u32 j = 0; j < 3; ++j)
            r.data[i][j] /= unitsPerYard;
    return r;
}

wmo::Matrix4 ToCull(const Matrix44f& m) {
    wmo::Matrix4 r;
    for (u32 i = 0; i < 4; ++i)
        for (u32 j = 0; j < 4; ++j)
            r.m[i][j] = m.data[i][j];
    return r;
}

// The view as 12.1 holds it, in world yards: the frustum's corners from the
// eye, look and up the RH view is built from, and world-to-clip.
wmo::CullView ViewOf(const Camera& cam, f32 aspect, f32 u) {
    const Vector3f eye = cam.GetSource();
    Vector3f fwd = cam.GetTarget() - eye;
    fwd = fwd.length() > 0.0f ? fwd.normalized() : Vector3f{1.0f, 0.0f, 0.0f};
    const Vector3f right = cross(fwd, cam.GetViewUp()).normalized();
    const Vector3f up = cross(right, fwd);
    const f32 tanV = std::tan(0.5f * cam.VerticalFovAt(aspect));
    const f32 tanH = tanV * aspect;
    wmo::CullView v;
    const f32 dists[2] = {cam.GetNearZ(), cam.GetFarZ()};
    const f32 ndc[4][2] = {{-1.0f, -1.0f}, {-1.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, -1.0f}};
    for (u32 q = 0; q < 2; ++q) {
        for (u32 i = 0; i < 4; ++i) {
            const f32 d = dists[q];
            const Vector3f c = eye + fwd * d + right * (ndc[i][0] * d * tanH) + up * (ndc[i][1] * d * tanV);
            v.corners[q * 4 + i] = {c.x / u, c.y / u, c.z / u};
        }
    }
    Matrix44f toUnits = Matrix44f::identity();
    toUnits.data[0][0] = toUnits.data[1][1] = toUnits.data[2][2] = u;
    v.worldToClip = ToCull(toUnits * cam.ViewRH() * cam.ProjectionRH(aspect));
    v.eye = {eye.x / u, eye.y / u, eye.z / u};
    return v;
}

wmo::Box Union(wmo::Box a, const wmo::Box& b) {
    a.minimum = {std::min(a.minimum.x, b.minimum.x), std::min(a.minimum.y, b.minimum.y),
                 std::min(a.minimum.z, b.minimum.z)};
    a.maximum = {std::max(a.maximum.x, b.maximum.x), std::max(a.maximum.y, b.maximum.y),
                 std::max(a.maximum.z, b.maximum.z)};
    return a;
}

// A doodad's world box (`CMapDoodadDef_ComputeWorldBounds` 0x141B3B1E0): its
// model's box placed, or its position while it has none.
wmo::Box DoodadBox(const model::Actor& d, f32 u) {
    const wmo::Matrix4 toWorld = ToCull(YardsOut(d.ScaledWorldTransform(), u));
    if (!d.bounds.valid) {
        const Vector3f p{toWorld.m[3][0], toWorld.m[3][1], toWorld.m[3][2]};
        return {p, p};
    }
    return wmo::transformBox({{d.bounds.min.x, d.bounds.min.y, d.bounds.min.z},
                              {d.bounds.max.x, d.bounds.max.y, d.bounds.max.z}},
                             toWorld);
}

// A doodad's subtree goes with it: its attachments animate through it alone.
void MarkCulled(model::ActorManager::Map& actors, model::Actor& a, bool view, bool shadow) {
    a.viewCulled = view;
    a.shadowCulled = shadow;
    for (const u32 c : a.children)
        if (const auto it = actors.find(c); it != actors.end() && it->second)
            MarkCulled(actors, *it->second, view, shadow);
}

bool Drawable(const model::Actor& a) {
    return !a.render.gpuGeosets.empty() &&
           (!a.render.skinning.HasSkeleton() || a.render.skinning.IsReady());
}

void CullPlacement(model::ActorManager::Map& actors, model::Actor& a, WmoSurfaceTable& table,
                   const wmo::CullView& view, const WowCameraWmo& cameraWmo, f32 u, u32 clockMs,
                   wmo::CullRect& exterior) {
    const auto source = std::static_pointer_cast<io::WmoModelAdapter>(a.animation.Source());
    const wmo::Model& model = source->SourceModel();
    const u32 groupCount = static_cast<u32>(model.root.groups.size());
    auto& doodads = table.CullDoodads();
    const auto& groupDoodads = table.GroupDoodads();

    // Each doodad's world box, kept while it stands still.
    std::vector<wmo::Box> doodadBoxes(doodads.size());
    std::vector<model::Actor*> doodadActors(doodads.size(), nullptr);
    for (u32 i = 0; i < doodads.size(); ++i) {
        const auto it = actors.find(doodads[i].actor);
        if (it == actors.end() || !it->second)
            continue;
        model::Actor& d = *it->second;
        doodadActors[i] = &d;
        auto& cull = doodads[i];
        if (!cull.boxed || cull.boxedFromModel != d.bounds.valid ||
            std::memcmp(&cull.boxedWith, &d.worldTransform, sizeof(Matrix44f)) != 0) {
            cull.box = DoodadBox(d, u);
            cull.boxedWith = d.worldTransform;
            cull.boxedFromModel = d.bounds.valid;
            cull.boxed = true;
        }
        doodadBoxes[i] = cull.box;
    }

    wmo::CullPlacement placement;
    placement.model = &model;
    const Matrix44f localToWorld = YardsOut(a.ScaledWorldTransform(), u);
    placement.localToWorld = ToCull(localToWorld);
    placement.worldToLocal = ToCull(Matrix44f::inverse(localToWorld));
    // CMapObjDefGroup+76: the MOGI box in the world, grown by its doodads'.
    std::vector<wmo::Box> groupBoxes(groupCount);
    for (u32 g = 0; g < groupCount; ++g) {
        groupBoxes[g] = wmo::transformBox(model.root.groups[g].bounds, placement.localToWorld);
        if (g < groupDoodads.size())
            for (const u32 d : groupDoodads[g])
                if (doodadActors[d])
                    groupBoxes[g] = Union(groupBoxes[g], doodadBoxes[d]);
    }
    placement.groupBoxes = groupBoxes;
    table.GroupWorldBoxes() = groupBoxes;
    const WmoSurfaceTable::LodState& lod = table.Lod();
    std::vector<u32> current(groupCount, 0);
    for (u32 g = 0; g < groupCount && g < lod.current.size(); ++g)
        current[g] = lod.current[g];
    placement.currentLod = current;
    // From outside at the far proxy's level, the proxy's group alone
    // (WmoSurfaceTable::LodVisible).
    if (!lod.cameraInside)
        for (const u32 special : {lod.context.special200, lod.context.special20})
            if (special != 0xFFu && lod.wmoLod == special)
                placement.proxyGroup = lod.context.firstExterior;
    placement.portals = &table.Portals();

    const bool inside = cameraWmo.actor == a.handle && cameraWmo.location.inside;
    const wmo::CullResult result =
        wmo::cullGroups(placement, view, inside ? &cameraWmo.location : nullptr, table.NextCullFrame(), exterior);
    if (inside)
        exterior = result.exterior;

    // The groups: every surface of an unseen one is culled.
    std::vector<u8> seen(groupCount, 0);
    for (const wmo::VisibleGroup& vg : result.groups)
        if (vg.group < groupCount)
            seen[vg.group] = 1;
    const auto& surfaces = table.Surfaces();
    a.render.viewCulledSurfaces.assign(surfaces.size(), 0);
    for (u32 s = 0; s < surfaces.size(); ++s)
        a.render.viewCulledSurfaces[s] = surfaces[s].group < groupCount && !seen[surfaces[s].group] ? 1 : 0;

    // The doodads (`CMapObjGroup_GatherDoodads` 0x141B7FBC0): through the
    // groups that gather them, each in its group's narrowed frustum, faded by
    // distance and size (`MapChunk_UpdateDoodadFades` 0x141B3B9B0).
    const wmo::DoodadFadeRule rule;
    // Whether doodad @p d is drawable with a fade above 0, its fade stepped
    // once per frame by whichever gather reaches it first.
    const auto faded = [&](u32 d) {
        auto& cull = doodads[d];
        if (!cull.ready && Drawable(*doodadActors[d])) {
            // A model that has just loaded fades in from 0.
            cull.ready = true;
            cull.fade = 0;
            cull.fadeMs = clockMs;
        }
        if (!cull.ready)
            return false;
        if (cull.fadeMs != clockMs) {
            const wmo::Box& box = doodadBoxes[d];
            const f32 size = std::max({box.maximum.x - box.minimum.x, box.maximum.y - box.minimum.y,
                                       box.maximum.z - box.minimum.z});
            const u16 target = cull.keepsFade ? u16(0xFF00) : wmo::doodadFadeTarget(box, size, view.eye, rule);
            cull.fade = wmo::stepDoodadFade(cull.fade, target, clockMs - cull.fadeMs);
            cull.fadeMs = clockMs;
        }
        return cull.fade != 0;
    };
    std::vector<u8> gathered(doodads.size(), 0);
    for (const wmo::VisibleGroup& vg : result.groups) {
        if (!vg.doodads || vg.group >= groupDoodads.size())
            continue;
        // An interior group has doodads only at LOD 0.
        if ((model.root.groups[vg.group].flags & 0x48u) == 0 && current[vg.group] != 0)
            continue;
        const wmo::CullFrustum frustum = wmo::frustumFromCorners(wmo::subCorners(view.corners, vg.rect));
        for (const u32 d : groupDoodads[vg.group]) {
            if (!doodadActors[d] || !faded(d))
                continue;
            if (vg.mask && !wmo::frustumTouchesMasked(frustum, doodadBoxes[d], vg.mask))
                continue;
            gathered[d] = 1;
        }
    }

    // The sun's casters (`ShadowCasters_GatherDoodads` 0x141B8E860): every
    // exterior group's doodads, seen or not, with a fade above 0; each joins
    // the cascades its box touches.
    std::vector<u8> casts(doodads.size(), 0);
    for (u32 g = 0; g < groupCount && g < groupDoodads.size(); ++g) {
        if ((model.root.groups[g].flags & 0x48u) == 0)
            continue;
        for (const u32 d : groupDoodads[g])
            if (doodadActors[d] && !casts[d] && faded(d))
                casts[d] = 1;
    }

    for (u32 d = 0; d < doodads.size(); ++d) {
        model::Actor* actor = doodadActors[d];
        if (!actor)
            continue;
        MarkCulled(actors, *actor, !gathered[d], !casts[d]);
        actor->render.hasCasterBox = true;
        actor->render.casterMin = doodadBoxes[d].minimum;
        actor->render.casterMax = doodadBoxes[d].maximum;
        // model+888: the fade, whole from 0xFF00.
        actor->modelState.fade = doodads[d].fade >= 0xFF00 ? 1.0f : doodads[d].fade * (1.0f / 65280.0f);
    }
}

} // namespace

void CullWmoViews(model::ActorManager::Map& actors, const Camera& camera, f32 aspect, f32 unitsPerYard,
                  const WowCameraWmo& cameraWmo, u32 clockMs) {
    std::vector<u32> handles;
    for (auto& [h, a] : actors)
        if (a && WmoTableOf(*a))
            handles.push_back(h);
    if (handles.empty())
        return;
    // The camera's WMO first: what its interior pass sees of the outside is
    // all the others are drawn in.
    std::sort(handles.begin(), handles.end(), [&](u32 x, u32 y) {
        const bool cx = x == cameraWmo.actor, cy = y == cameraWmo.actor;
        return cx != cy ? cx : x < y;
    });
    const wmo::CullView view = ViewOf(camera, aspect, unitsPerYard);
    wmo::CullRect exterior{0.0f, 0.0f, 1.0f, 1.0f};
    for (const u32 h : handles) {
        model::Actor& a = *actors.at(h);
        WmoSurfaceTable& table = *WmoTableOf(a);
        CullPlacement(actors, a, table, view, cameraWmo, unitsPerYard, clockMs, exterior);
    }
}

} // namespace whiteout::flakes::renderer::profiles::wow

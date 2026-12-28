#include "renderer/profiles/overwatch/ow_surface_table.h"

#include "io/ow/ow_graphs.h"
#include "io/ow/ow_model_adapter.h"
#include "renderer/profiles/overwatch/overwatch_profile.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::overwatch {

namespace {

using Desc = io::OwSurfaceDesc;

/// The square of how far @p p is from triangle @p a @p b @p c.
f32 SquaredDistance(const Vector3f& p, const Vector3f& a, const Vector3f& b, const Vector3f& c) {
    const auto clamped = [](f32 v) { return std::clamp(v, 0.0f, 1.0f); };
    const auto toEdge = [&](const Vector3f& from, const Vector3f& to) {
        const Vector3f way = to - from;
        const f32 length = way.dot(way);
        const Vector3f off = p - (from + way * (length > 0.0f ? clamped((p - from).dot(way) / length) : 0.0f));
        return off.dot(off);
    };
    const Vector3f normal = cross(b - a, c - a);
    const f32 area = normal.dot(normal);
    if (area > 0.0f && cross(b - a, p - a).dot(normal) >= 0.0f && cross(c - b, p - b).dot(normal) >= 0.0f &&
        cross(a - c, p - c).dot(normal) >= 0.0f) {
        const f32 height = (p - a).dot(normal);
        return height * height / area;
    }
    return std::min({toEdge(a, b), toEdge(b, c), toEdge(c, a)});
}

/// OwSurface::ground, by a few points of the decal and the triangles about them.
i32 GroundOf(const io::OwModelAdapter& adapter, std::span<const OwSurface> surfaces, usize decal) {
    constexpr usize kPoints = 8;
    constexpr f32 kReach = 0.1f; // Metres.
    using Geoset = io::OwModelAdapter::Geoset;
    const std::span<const Geoset> geosets = adapter.Geosets();
    const auto eachTriangle = [&](usize g, auto&& visit) {
        const Geoset& geoset = geosets[g];
        const std::vector<Vector3f>& at =
            adapter.Pieces()[geoset.piece].model.submeshes[geoset.submesh].positions;
        for (usize i = 0; i + 2 < geoset.indices.size(); i += 3)
            visit(i / 3, at[geoset.vertices[geoset.indices[i]]], at[geoset.vertices[geoset.indices[i + 1]]],
                  at[geoset.vertices[geoset.indices[i + 2]]]);
    };
    const usize step = std::max<usize>(geosets[decal].indices.size() / 3 / kPoints, 1);
    std::vector<Vector3f> points;
    eachTriangle(decal, [&](usize i, const Vector3f& a, const Vector3f& b, const Vector3f& c) {
        if (i % step == 0)
            points.push_back((a + b + c) / 3.0f);
    });
    if (points.empty())
        return OwSurface::kDeferredGround;
    Vector3f low = points[0], high = points[0];
    for (const Vector3f& p : points) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    const auto apart = [](f32 a, f32 b, f32 c, f32 from, f32 to) {
        return std::max({a, b, c}) < from - kReach || std::min({a, b, c}) > to + kReach;
    };
    i32 ground = OwSurface::kNoGround;
    f32 most = 0.0f;
    std::vector<f32> nearest;
    for (usize g = 0; g < surfaces.size(); ++g) {
        if (geosets[g].piece != geosets[decal].piece || surfaces[g].blend == core::BlendClass::Transparent)
            continue;
        nearest.assign(points.size(), kReach * kReach);
        eachTriangle(g, [&](usize, const Vector3f& a, const Vector3f& b, const Vector3f& c) {
            if (apart(a.x, b.x, c.x, low.x, high.x) || apart(a.y, b.y, c.y, low.y, high.y) ||
                apart(a.z, b.z, c.z, low.z, high.z))
                return;
            for (usize i = 0; i < points.size(); ++i)
                nearest[i] = std::min(nearest[i], SquaredDistance(points[i], a, b, c));
        });
        f32 close = 0.0f;
        for (const f32 d : nearest)
            close += kReach - std::sqrt(d);
        if (close > most) {
            most = close;
            ground = static_cast<i32>(g);
        }
    }
    // A skin the G-buffer may have no room for: it has one lookup for them all.
    if (ground >= 0 && surfaces[static_cast<usize>(ground)].deferrable() &&
        surfaces[static_cast<usize>(ground)].desc.kind != Desc::Kind::Skin)
        return OwSurface::kDeferredGround;
    return ground;
}

} // namespace

bool OwSurface::deferrable() const {
    return blend != core::BlendClass::Transparent &&
           (desc.kind == Desc::Kind::Standard || desc.kind == Desc::Kind::Skin) &&
           (!desc.emits() || desc.emissionIsMask) && desc.ownLight.of != io::OwOwnLightDesc::Of::Backdrop;
}

bool OwSurfaceTable::ReadsDepth() const {
    return std::ranges::any_of(surfaces_, [](const OwSurface& s) { return s.graph && s.graph->readsDepth(); });
}

namespace {

/// @p plain, whose material has a graph, drawn by that.
OwSurface GraphSurface(const OwSurface& plain, const io::OwModelAdapter::GraphMaps& maps) {
    const io::OwGraphDesc& graph = plain.desc.graph;
    OwSurface out;
    out.graph = graph.of;
    out.skin = plain.skin;
    out.standIn = std::make_shared<const OwSurface>(plain);
    out.desc.kind = graph.of->lit() ? Desc::Kind::Standard : Desc::Kind::Unlit;
    out.desc.over = plain.desc.over;
    out.desc.twoSided = plain.desc.twoSided;
    out.desc.placeUvSet = plain.desc.placeUvSet;
    const bool over = plain.blend == core::BlendClass::Transparent;
    out.desc.alpha = over ? Desc::Alpha::Blend : graph.of->cuts() ? Desc::Alpha::Cutout : Desc::Alpha::Opaque;
    out.blend = over ? core::BlendClass::Transparent
                : graph.of->cuts() ? core::BlendClass::AlphaKey
                                   : core::BlendClass::Opaque;
    out.maps.fill(-1);
    std::ranges::copy(maps, out.maps.begin());
    static_assert(std::tuple_size_v<io::OwModelAdapter::GraphMaps> == Desc::kDetail);
    out.maps[Desc::kDetail] = plain.maps[Desc::kDetail];
    out.constants = BuildOwGraphConstants(graph, OverwatchProfile::kMetresToRendererUnits);
    out.game = plain.game;
    out.gameMaps = plain.gameMaps;
    out.node = plain.node;
    return out;
}

} // namespace

std::unique_ptr<OwSurfaceTable> BuildOwSurfaceTable(const io::OwModelAdapter& adapter) {
    std::vector<OwSurface> surfaces;
    surfaces.reserve(adapter.Geosets().size());
    for (usize g = 0; g < adapter.Geosets().size(); ++g) {
        OwSurface surface;
        surface.desc = adapter.SurfaceOf(g).desc;
        surface.maps = adapter.MapsOf(g);
        surface.cube = adapter.CubeOf(g);
        if (surface.desc.kind == Desc::Kind::Skin)
            surface.skin = surface.maps[Desc::kSkinTable];
        surface.game = adapter.SurfaceOf(g).game;
        if (surface.game)
            surface.node = adapter.OnlyNodeOf(g);
        for (const io::OwModelAdapter::GameMap& map : adapter.GameMapsOf(g))
            surface.gameMaps.emplace_back(map.reg, map.texture);
        surface.constants = BuildOwMaterialConstants(surface.desc, OverwatchProfile::kMetresToRendererUnits);
        switch (surface.desc.alpha) {
        case io::OwSurfaceDesc::Alpha::Opaque:
            surface.blend = core::BlendClass::Opaque;
            break;
        case io::OwSurfaceDesc::Alpha::Cutout:
        case io::OwSurfaceDesc::Alpha::Strands:
            surface.blend = core::BlendClass::AlphaKey;
            break;
        case io::OwSurfaceDesc::Alpha::Blend:
            surface.blend = core::BlendClass::Transparent;
            break;
        }
        if (surface.desc.graph)
            surface = GraphSurface(surface, adapter.GraphMapsOf(g));
        surfaces.push_back(std::move(surface));
    }
    const usize geosets = surfaces.size();
    for (usize g = 0; g < geosets; ++g)
        if (surfaces[g].desc.kind == Desc::Kind::Decal)
            surfaces[g].ground = GroundOf(adapter, surfaces, g);
    for (usize g = 0; g < geosets; ++g) {
        if (surfaces[g].desc.alpha != io::OwSurfaceDesc::Alpha::Strands)
            continue;
        OwSurface soft = surfaces[g];
        soft.blend = core::BlendClass::Transparent;
        soft.soft = true;
        soft.game = nullptr;
        surfaces[g].softOver = static_cast<u32>(surfaces.size());
        surfaces.push_back(soft);
    }
    return std::make_unique<OwSurfaceTable>(std::move(surfaces));
}

} // namespace whiteout::flakes::renderer::profiles::overwatch

// The UV workspace's edits, quick unwrap and the sets (uv_edits.h).

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/geometry_edits.h"
#include "edit/uv_edit.h"
#include "edit/uv_edits.h"
#include "edit/uv_edits_shared.h"
#include "edit/uv_sets.h"
#include "edit/uv_state.h"
#include "export/uv_charts.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/element_set.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/uv/checks.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/geometry/uv/seams.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

using uv_detail::ModelOf;
using uv_detail::SetOf;
using uv_detail::MethodOf;
using uv_detail::LevelOf;
using uv_detail::ViewMesh;
using uv_detail::SelectedFaces;
using uv_detail::IslandsOfFaces;
using uv_detail::VertexMirror;
using uv_detail::PartName;
using uv_detail::CloseCuts;
using uv_detail::SelectedMeshes;
using uv_detail::SeamsInside;
using uv_detail::UnwrapFaces;
using uv_detail::TwinOf;
using uv_detail::PackImages;
using uv_detail::ImageMaps;
using uv_detail::MapsOf;
using uv_detail::kDefaultResolution;

// ---- Quick unwrap ----------------------------------------------------------------------

u32 PresetReplaces(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    u32 out = 0;
    for (const u32 m : UvMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!view)
            continue;
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        for (u32 island = 0; island < islands.count; ++island) {
            if (!uv::IslandHasNoMap(*view, islands, island, set) && !uv::IslandIsFree(*view, islands, island, set))
                ++out;
        }
    }
    return out;
}

UvRefusal PresetCmd(const ElementScope& scope, UvPreset preset) {
    if (preset == UvPreset::Prop && !ShapeChartsAvailable())
        return {"edit.uv.seams.from_shape.unavailable"};
    const u32 set = SetOf(scope);
    const UvViewOptions& view = scope.session.UvView();
    const bool selected = !ActiveUvPicks(scope.session).EmptyAt(LevelOf(scope));
    scope.session.Settle();
    const std::vector<u32> meshes = selected ? SelectedMeshes(scope) : UvMeshes(scope);
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    // The faces, read on the views before the weld: it keeps the numbering.
    std::vector<std::vector<u32>> faces(meshes.size());
    for (usize i = 0; i < meshes.size(); ++i) {
        const wem::Mesh* v = ViewMesh(scope, meshes[i]);
        if (!v || !v->hasConnectivity())
            continue;
        if (selected) {
            faces[i] = SelectedFaces(scope, meshes[i], *v);
        } else {
            for (u32 f = 0; f < v->topology().faceCount(); ++f)
                if (!v->topology().isDeleted(geom::FaceId(f)))
                    faces[i].push_back(f);
        }
    }
    UvEdit edit;
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    wem::Model& model = ModelOf(scope.session);
    const auto restore = [&]() {
        for (const MeshGeometryEdit::Change& change : edit.changes)
            if (change.before)
                model.meshes[change.mesh] = *change.before;
    };
    constexpr u32 kResolution = kDefaultResolution;
    bool limbs = false;
    UvRefusal said;
    std::vector<uv::UvIslands> islands(meshes.size());
    std::vector<std::vector<u8>> movable(meshes.size());
    for (usize i = 0; i < meshes.size(); ++i) {
        wem::Mesh& mesh = model.meshes[meshes[i]];
        uv::EnsureUvSet(mesh, set);
        // 1. Seams, added to what is there.
        switch (preset) {
        case UvPreset::Character: {
            const uv::SkeletonSeams seams = uv::SeamsFromSkeleton(model, meshes[i], mesh, set, VertexMirror(mesh));
            limbs = limbs || seams.ok();
            break;
        }
        case UvPreset::Prop: {
            std::vector<geom::FaceId> ids;
            for (const u32 f : faces[i])
                ids.push_back(geom::FaceId(f));
            ChartsFromShape(mesh, ids, set, view.detail);
            break;
        }
        case UvPreset::HardSurface: {
            const geom::ElementSet sharp = geom::SharpEdges(mesh, view.seamAngle * 0.01745329252f);
            std::vector<geom::EdgeId> cuts;
            const geom::Topology& topology = mesh.topology();
            for (const u32 e : sharp.edges)
                for (u32 side = 0; side < 2; ++side) {
                    const geom::FaceId f = topology.face(geom::Topology::halfedge(geom::EdgeId(e), side));
                    if (f.valid() && std::binary_search(faces[i].begin(), faces[i].end(), f.value())) {
                        cuts.push_back(geom::EdgeId(e));
                        break;
                    }
                }
            uv::ApplyMarks(mesh, set, cuts, true);
            break;
        }
        }
        // 2. Unwrap every island the faces are in, a closed one opened first.
        UvRefusal one;
        UnwrapFaces(meshes[i], mesh, faces[i], set, MethodOf(scope), UvFrontOf(scope.session.Document()), one);
        // Its closing seams are the preset's own doing; an unsettled solve is not.
        if (!said.Refused() && one.Refused() && std::strcmp(one.key, "edit.uv.unwrap.unsettled") == 0)
            said = std::move(one);
        islands[i] = uv::BuildUvIslands(mesh, set);
        const std::vector<u32> list = IslandsOfFaces(islands[i], faces[i]);
        // 3. Stacked through the mirror, or turned square.
        if (preset == UvPreset::Character) {
            const std::vector<u32> mirror = VertexMirror(mesh);
            std::vector<u8> done(islands[i].count, 0);
            for (const u32 island : list) {
                const u32 twin = TwinOf(mesh, islands[i], island, mirror);
                if (done[island] || twin == wem::kInvalidIndex || done[twin] ||
                    !std::binary_search(list.begin(), list.end(), twin))
                    continue;
                done[island] = done[twin] = 1;
                uv::Stack(mesh, islands[i], island, twin, set, mirror);
            }
        } else {
            for (const u32 island : list) {
                uv::OrientIsland(mesh, islands[i], island, set);
                if (preset == UvPreset::HardSurface)
                    uv::Rectangle(mesh, islands[i], island, set);
            }
        }
        // 4. One density over what was remade.
        const f32 density = uv::MedianDensity(mesh, islands[i], set, kResolution, false);
        if (density > 0.0f)
            uv::MatchDensity(mesh, islands[i], list, set, density, kResolution);
        movable[i].assign(islands[i].count, 0);
        for (const u32 island : list)
            movable[i][island] = 1;
    }
    if (preset == UvPreset::Character && !limbs) {
        restore();
        UvRefusal out{"edit.uv.refused.no_limbs"};
        out.next.kind = UvNextKind::Prop;
        return out;
    }
    // 5. Packed, one map per image, around everything the preset did not make.
    uv::PackOptions pack = PackOptionsOf(view);
    pack.refuseTiling = false;
    ImageMaps maps;
    MapsOf(scope, meshes, islands, movable, set, maps);
    PackImages(maps.maps, pack);
    CommitUvEdit(scope, edit);
    return said;
}

UvRefusal ClearSeamsInsideCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    const std::vector<u32> meshes = SelectedMeshes(scope);
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    scope.session.Settle();
    // The marked edges both of whose faces are selected, read on the views.
    std::vector<std::vector<u32>> inside(meshes.size());
    for (usize i = 0; i < meshes.size(); ++i)
        if (const wem::Mesh* v = ViewMesh(scope, meshes[i]))
            inside[i] = SeamsInside(scope, meshes[i], *v);
    UvEdit edit;
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    UvRefusal said;
    bool any = false;
    for (usize i = 0; i < meshes.size(); ++i) {
        if (inside[i].empty())
            continue;
        any = true;
        wem::Mesh& mesh = ModelOf(scope.session).meshes[meshes[i]];
        std::vector<geom::EdgeId> ids;
        for (const u32 e : inside[i])
            ids.push_back(geom::EdgeId(e));
        uv::ApplyMarks(mesh, set, ids, false);
        // Sewn whatever Live says: clearing inside is asking for one piece.
        const u32 closed = CloseCuts(mesh, inside[i], set, MethodOf(scope));
        if (closed != wem::kInvalidIndex && !said.Refused())
            said = {"edit.uv.seam.left_closed", 0, 0, PartName(mesh, closed)};
    }
    if (!any) {
        for (const MeshGeometryEdit::Change& change : edit.changes)
            if (change.before)
                ModelOf(scope.session).meshes[change.mesh] = *change.before;
        return {"edit.uv.refused.no_seams_inside"};
    }
    CommitUvEdit(scope, edit);
    return said;
}

// ---- Sets --------------------------------------------------------------------------------

UvRefusal UnwrapForOcclusionCmd(const ElementScope& scope, u32 padding, f32 detail, f32* coverage) {
    if (!ShapeChartsAvailable())
        return {"edit.uv.seams.from_shape.unavailable"};
    EditSession& session = scope.session;
    session.Settle();
    wem::Model& model = ModelOf(session);
    UvSetEdit edit;
    // Set 1 where any mesh lacks it: a copy of set 0, as Add makes it.
    if (UvSetCount(model) < 2) {
        if (const std::optional<UvSetRefusal> refused = AddUvSet(scope, 0, edit))
            return {refused->key};
    }
    f32 least = 1.0f;
    for (const u32 m : UvMeshes(scope)) {
        wem::Mesh& mesh = model.meshes[m];
        auto found = std::find_if(edit.meshes.begin(), edit.meshes.end(),
                                  [m](const UvSetEdit::MeshChange& c) { return c.mesh == m; });
        std::shared_ptr<const wem::Mesh> before =
            found != edit.meshes.end() ? found->before : std::make_shared<const wem::Mesh>(mesh);
        if (!mesh.hasConnectivity())
            mesh.ensureConnectivity();
        const OcclusionResult result = UnwrapForOcclusion(mesh, 1, padding, detail);
        if (!result.ok()) {
            // Back as it was, every mesh: the button is one step or none.
            for (const UvSetEdit::MeshChange& change : edit.meshes)
                if (change.before)
                    model.meshes[change.mesh] = *change.before;
            if (found == edit.meshes.end())
                mesh = *before;
            // The one reason the unwrap gives is the charting's: no xatlas.
            return {"edit.uv.seams.from_shape.unavailable"};
        }
        least = std::min(least, result.coverage);
        const std::shared_ptr<const wem::Mesh> after = std::make_shared<const wem::Mesh>(mesh);
        if (found != edit.meshes.end())
            found->after = after;
        else
            edit.meshes.push_back({m, before, after});
    }
    std::sort(edit.meshes.begin(), edit.meshes.end(),
              [](const UvSetEdit::MeshChange& a, const UvSetEdit::MeshChange& b) { return a.mesh < b.mesh; });
    edit.activeAfter = 1;
    if (coverage)
        *coverage = least;
    session.Commit(std::move(edit));
    return {};
}

} // namespace whiteout::flakes::edit

// The UV workspace's edits, check (uv_edits.h).

#include "edit/element_edits.h"
#include "edit/opaque_cache.h"
#include "edit/uv_edits.h"
#include "edit/uv_edits_shared.h"
#include "edit/uv_pick.h"
#include "edit/uv_state.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/uv/checks.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/geometry/uv/seams.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

using uv_detail::ModelOf;
using uv_detail::SetOf;
using uv_detail::ViewMesh;
using uv_detail::Sorted;
using uv_detail::SelectedFaces;
using uv_detail::IslandsOfFaces;
using uv_detail::PartName;
using uv_detail::OverSelection;
using uv_detail::UvTargetCache;
using uv_detail::ApplySeams;
using uv_detail::kDefaultResolution;

// ---- Check -------------------------------------------------------------------------------

const UvProblems& CachedProblems(const ElementScope& scope) {
    static const UvProblems kNone;
    OpaqueCache& opaque = scope.session.UvCache();
    UvTargetCache* cache = opaque.Get<UvTargetCache>();
    if (!cache)
        cache = &opaque.Set(new UvTargetCache());
    const UvViewOptions& view = scope.session.UvView();
    const u32 set = SetOf(scope);
    const u32 generation = scope.session.Generation();
    const u32 resolution = view.packResolution != 0 ? view.packResolution : kDefaultResolution;
    const std::vector<u32> meshes = UvMeshes(scope);
    u64 options = (static_cast<u64>(resolution) << 32) ^ static_cast<u64>(view.stretchThreshold * 1000.0f) ^
                  (static_cast<u64>(meshes.size()) << 48);
    for (const u32 m : meshes)
        options = options * 1099511628211ull ^ m;
    if (cache->problemsValid && cache->problemsSet == set && cache->problemsGeneration == generation &&
        cache->problemsOptions == options)
        return cache->problems;
    // Every target first: the cache grows as it is asked.
    for (const u32 m : meshes)
        CachedUvTarget(scope, m);
    cache = opaque.Get<UvTargetCache>();
    if (!cache)
        return kNone;
    UvProblems out;
    out.islandOfFace.resize(scope.offered.size());
    const wem::Document& document = scope.session.Document();
    // One map per image, as Pack has it.
    std::map<u32, std::vector<u32>> byImage;
    for (const u32 m : meshes)
        byImage[UvImageOf(document, scope.session.ModelIndex(), scope.session.Profile(), m, set)].push_back(m);
    for (const auto& [image, members] : byImage) {
        std::vector<uv::UvCheckInput> inputs;
        std::vector<u32> meshOf;
        for (const u32 m : members) {
            const wem::Mesh* at = ViewMesh(scope, m);
            if (!at || m >= cache->meshes.size() || !cache->meshes[m].valid)
                continue;
            inputs.push_back({at, &cache->meshes[m].target.islands, set});
            meshOf.push_back(m);
            out.islandOfFace[m] = cache->meshes[m].target.islands.islandOfFace;
        }
        uv::UvCheckOptions check;
        check.resolution = resolution;
        check.stretchThreshold = view.stretchThreshold;
        // A texture that tiles has nothing outside it.
        if (image < document.textures.size())
            check.wraps = (document.textures[image].flags & 0x3u) != 0;
        uv::UvChecks result = uv::CheckUv(inputs, check);
        const auto refOf = [&](const uv::UvIslandRef& r) {
            const u32 m = meshOf[r.input];
            const uv::UvIslands& islands = cache->meshes[m].target.islands;
            const std::span<const u32> faces = islands.facesOf(r.island);
            return UvProblemRef{m, r.island, faces.empty() ? 0u : faces.front(),
                                uv::IslandIsFree(*inputs[r.input].mesh, islands, r.island, set)};
        };
        const std::pair<const std::vector<uv::UvIslandRef>*, UvCheckRow> rows[] = {
            {&result.overlapping, UvCheckRow::Overlapping}, {&result.flipped, UvCheckRow::Flipped},
            {&result.stretched, UvCheckRow::Stretched},     {&result.outside, UvCheckRow::Outside},
            {&result.noMap, UvCheckRow::NoMap},             {&result.rings, UvCheckRow::Rings},
            {&result.density, UvCheckRow::Density},         {&result.flatColour, UvCheckRow::FlatColour}};
        for (const auto& [refs, row] : rows)
            for (const uv::UvIslandRef& r : *refs)
                out.rows[static_cast<u32>(row)].push_back(refOf(r));
        for (const auto& [a, b] : result.overlapPairs)
            out.overlapPairs.emplace_back(refOf(a), refOf(b));
        out.stacks += result.stacks;
        if (!result.overlapTexels.empty())
            out.overlapMaps.push_back({resolution, std::move(result.overlapTexels)});
    }
    cache->problems = std::move(out);
    cache->problemsSet = set;
    cache->problemsGeneration = generation;
    cache->problemsOptions = options;
    cache->problemsValid = true;
    return cache->problems;
}

bool UnwrapHasWork(const ElementScope& scope) {
    if (!CachedProblems(scope).Row(UvCheckRow::NoMap).empty())
        return true;
    // A slit waiting for a solve: the targets' own pending edges (U4).
    for (const UvPickTarget* target : CachedUvTargets(scope))
        for (const u8 state : target->meshEdges)
            if (state & UvPickTarget::kEdgePending)
                return true;
    return false;
}

namespace {

/// @p refs as a notice's parts: per mesh, one face of each island.
std::vector<UvNext::Part> PartsOf(std::span<const UvProblemRef> refs) {
    std::map<u32, std::vector<u32>> faces;
    for (const UvProblemRef& r : refs)
        faces[r.mesh].push_back(r.face);
    std::vector<UvNext::Part> out;
    for (auto& [mesh, list] : faces)
        out.push_back({mesh, {}, Sorted(std::move(list))});
    return out;
}

} // namespace

UvRefusal CutRingCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    UvRefusal said;
    const UvRefusal refused = OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const wem::skinning::PointTable points = wem::skinning::BuildPointTable(mesh);
        uv::SeamPathOptions options;
        options.visible = UvFrontOf(scope.session.Document());
        std::vector<u32> cuts;
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh))) {
            if (island >= islands.loops.size() || islands.loops[island] < 2)
                continue;
            const uv::SeamPath path = uv::RingSeam(mesh, points, islands, island, options);
            for (const geom::EdgeId e : path.edges)
                cuts.push_back(e.value());
        }
        if (cuts.empty())
            return {};
        UvRefusal one = ApplySeams(scope, m, mesh, Sorted(std::move(cuts)), true);
        if (!said.Refused())
            said = std::move(one);
        return {};
    });
    return refused.Refused() ? refused : said;
}

UvRefusal FixCmd(const ElementScope& scope, UvCheckRow row, bool shipped) {
    const UvProblems problems = CachedProblems(scope);
    std::vector<UvProblemRef> islands;
    if (row == UvCheckRow::Overlapping) {
        // The touched side of each overlap; both sides only when neither was
        // touched and the file's own overlaps were asked for.
        for (const auto& [a, b] : problems.overlapPairs) {
            if (a.touched)
                islands.push_back(a);
            if (b.touched)
                islands.push_back(b);
            if (!a.touched && !b.touched && shipped) {
                islands.push_back(a);
                islands.push_back(b);
            }
        }
    } else {
        islands = problems.Row(row);
    }
    if (islands.empty())
        return {"edit.uv.refused.empty_selection"};
    UvNext next;
    next.kind = UvNextKind::Pack;
    next.parts = PartsOf(islands);
    SelectNext(scope, next);
    const UvViewOptions& view = scope.session.UvView();
    switch (row) {
    case UvCheckRow::Overlapping:
    case UvCheckRow::Outside:
        return PackCmd(scope, PackOptionsOf(view), UvPackScope::Selection);
    case UvCheckRow::Flipped:
    case UvCheckRow::Stretched:
        return RelaxCmd(scope, view.relaxPasses);
    case UvCheckRow::NoMap:
        return Unwrap(scope);
    case UvCheckRow::Rings:
        return CutRingCmd(scope);
    case UvCheckRow::Density:
        return MatchDensityCmd(scope, view.packResolution);
    case UvCheckRow::FlatColour:
    case UvCheckRow::Count:
        break;
    }
    // Information: selected, and nothing run on it.
    return {};
}

UvRefusal CheckNotice(const ElementScope& scope, const UvProblems& before) {
    const UvProblems& after = CachedProblems(scope);
    // Whether @p a and @p b, faces now, were islands that already overlapped.
    const auto islandBefore = [&](const UvProblemRef& r) {
        return r.mesh < before.islandOfFace.size() && r.face < before.islandOfFace[r.mesh].size()
                   ? before.islandOfFace[r.mesh][r.face]
                   : wem::kInvalidIndex;
    };
    const auto overlappedBefore = [&](const UvProblemRef& a, const UvProblemRef& b) {
        const u32 ia = islandBefore(a);
        const u32 ib = islandBefore(b);
        for (const auto& [x, y] : before.overlapPairs)
            if ((x.mesh == a.mesh && x.island == ia && y.mesh == b.mesh && y.island == ib) ||
                (x.mesh == b.mesh && x.island == ib && y.mesh == a.mesh && y.island == ia))
                return true;
        return false;
    };
    // An island the edit touched, newly on others: the first one found, and
    // how many it now lies on.
    std::vector<UvProblemRef> moved;
    u32 count = 0;
    for (const auto& [a, b] : after.overlapPairs) {
        if (!(a.touched || b.touched) || overlappedBefore(a, b))
            continue;
        const UvProblemRef& mine = a.touched ? a : b;
        if (moved.empty() || (moved.front().mesh == mine.mesh && moved.front().island == mine.island))
            ++count;
        if (std::none_of(moved.begin(), moved.end(),
                         [&](const UvProblemRef& r) { return r.mesh == mine.mesh && r.island == mine.island; }))
            moved.push_back(mine);
    }
    const wem::Model& model = ModelOf(scope.session);
    if (!moved.empty()) {
        UvRefusal out{"edit.uv.overlap.new", count, 0,
                      moved.front().mesh < model.meshes.size() ? PartName(model.meshes[moved.front().mesh], moved.front().face)
                                                               : std::string()};
        out.next.kind = UvNextKind::Pack;
        out.next.parts = PartsOf(moved);
        return out;
    }
    // A touched island that is newly a ring.
    std::vector<UvProblemRef> rings;
    for (const UvProblemRef& r : after.Row(UvCheckRow::Rings)) {
        if (!r.touched)
            continue;
        const u32 was = islandBefore(r);
        const std::vector<UvProblemRef>& old = before.Row(UvCheckRow::Rings);
        if (std::none_of(old.begin(), old.end(), [&](const UvProblemRef& o) { return o.mesh == r.mesh && o.island == was; }))
            rings.push_back(r);
    }
    if (!rings.empty()) {
        UvRefusal out{"edit.uv.ring.made", static_cast<u32>(rings.size()), 0,
                      rings.front().mesh < model.meshes.size() ? PartName(model.meshes[rings.front().mesh], rings.front().face)
                                                               : std::string()};
        out.next.kind = UvNextKind::CutRing;
        out.next.parts = PartsOf(rings);
        return out;
    }
    return {};
}

} // namespace whiteout::flakes::edit

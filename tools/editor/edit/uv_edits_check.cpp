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
#include <whiteout/models/wem/geometry/uv/flatten.h>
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

namespace {

using ProblemsValue = DerivedValue<UvProblemsKey, UvProblems>;

/// What the checks read, on its own: the meshes that draw one image are one map.
struct CheckInput {
    struct Part {
        u32 mesh = wem::kInvalidIndex;
        wem::Mesh copy;
        uv::UvIslands islands;
    };
    struct Map {
        std::vector<Part> parts;
        bool wraps = false; ///< A texture that tiles has nothing outside it.
    };
    std::vector<Map> maps;
    usize offered = 0;
};

UvProblemsKey KeyOf(const ElementScope& scope) {
    const UvViewOptions& view = scope.session.UvView();
    return {scope.session.Generation(), SetOf(scope),
            view.packResolution != 0 ? view.packResolution : kDefaultResolution, view.stretchThreshold,
            UvMeshes(scope)};
}

CheckInput TakeCheckInput(const ElementScope& scope, const UvProblemsKey& key) {
    CheckInput input;
    input.offered = scope.offered.size();
    // One map per image, as Pack has it.
    const wem::Document& document = scope.session.Document();
    std::map<u32, std::vector<u32>> byImage;
    for (const u32 m : key.meshes)
        byImage[UvImageOf(document, scope.session.ModelIndex(), scope.session.Profile(), m, key.set)].push_back(m);
    for (const auto& [image, members] : byImage) {
        CheckInput::Map map;
        map.wraps = image < document.textures.size() && (document.textures[image].flags & 0x3u) != 0;
        for (const u32 m : members) {
            const UvPickTarget* target = CachedUvTarget(scope, m);
            const wem::Mesh* mesh = ViewMesh(scope, m);
            if (target && mesh)
                map.parts.push_back({m, *mesh, target->islands});
        }
        input.maps.push_back(std::move(map));
    }
    return input;
}

/// Any thread.
UvProblems CheckProblems(CheckInput input, const UvProblemsKey& key) {
    UvProblems out;
    out.islandOfFace.resize(input.offered);
    for (const CheckInput::Map& map : input.maps) {
        std::vector<uv::UvCheckInput> inputs;
        for (const CheckInput::Part& part : map.parts) {
            inputs.push_back({&part.copy, &part.islands, key.set});
            out.islandOfFace[part.mesh] = part.islands.islandOfFace;
        }
        uv::UvCheckOptions check;
        check.resolution = key.resolution;
        check.stretchThreshold = key.stretchThreshold;
        check.wraps = map.wraps;
        uv::UvChecks result = uv::CheckUv(inputs, check);
        const auto refOf = [&](const uv::UvIslandRef& r) {
            const CheckInput::Part& part = map.parts[r.input];
            const std::span<const u32> faces = part.islands.facesOf(r.island);
            return UvProblemRef{part.mesh, r.island, faces.empty() ? 0u : faces.front(),
                                uv::IslandIsFree(part.copy, part.islands, r.island, key.set)};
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
            out.overlapMaps.push_back({key.resolution, std::move(result.overlapTexels)});
    }
    return out;
}

} // namespace

const UvProblems& CachedProblems(const ElementScope& scope) {
    const UvProblemsKey key = KeyOf(scope);
    return scope.session.State<ProblemsValue>().Now(key,
                                                    [&] { return CheckProblems(TakeCheckInput(scope, key), key); });
}

Shown<UvProblemsKey, UvProblems> LatestProblems(const ElementScope& scope) {
    const UvProblemsKey key = KeyOf(scope);
    return scope.session.State<ProblemsValue>().Latest(
        key, scope.session.Workers(), [&] { return TakeCheckInput(scope, key); },
        [key](CheckInput input) { return CheckProblems(std::move(input), key); });
}

namespace {

using MeasuresValue = DerivedValue<UvMeasuresKey, UvMeasures>;

/// Any thread.
UvMeasures MeasureIslands(const std::vector<wem::Mesh>& meshes, const UvMeasuresKey& key) {
    UvMeasures out;
    out.meshes.resize(key.meshes.empty() ? 0 : key.meshes.back() + 1);
    for (usize i = 0; i < key.meshes.size(); ++i) {
        const wem::Mesh& mesh = meshes[i];
        uv::UvIslands islands = uv::BuildUvIslands(mesh, key.set);
        UvMeasures::Mesh& of = out.meshes[key.meshes[i]];
        of.islands.resize(islands.count);
        const std::vector<f32> stretch = uv::FaceStretch(mesh, islands, key.set);
        for (u32 island = 0; island < islands.count; ++island) {
            UvMeasures::Island& at = of.islands[island];
            for (const u32 f : islands.facesOf(island)) {
                if (f >= stretch.size() || stretch[f] <= 0.0f)
                    continue;
                at.stretch += stretch[f];
                ++at.faces;
                at.worst = std::max(at.worst, stretch[f]);
            }
            at.density = uv::TexelDensity(mesh, islands, island, key.set, key.resolution);
        }
        of.islandOfFace = std::move(islands.islandOfFace);
    }
    return out;
}

} // namespace

Shown<UvMeasuresKey, UvMeasures> LatestMeasures(const ElementScope& scope) {
    const UvViewOptions& view = scope.session.UvView();
    const UvMeasuresKey key{scope.session.Generation(), SetOf(scope),
                            view.packResolution != 0 ? view.packResolution : kDefaultResolution,
                            Sorted(UvMeshes(scope))};
    return scope.session.State<MeasuresValue>().Latest(
        key, scope.session.Workers(),
        [&] {
            std::vector<wem::Mesh> meshes;
            for (const u32 m : key.meshes) {
                const wem::Mesh* mesh = ViewMesh(scope, m);
                meshes.push_back(mesh ? *mesh : wem::Mesh{});
            }
            return meshes;
        },
        [key](const std::vector<wem::Mesh>& meshes) { return MeasureIslands(meshes, key); });
}

UvSummary Summarise(const ElementScope& scope, const UvMeasures& measures) {
    UvSummary out;
    f64 stretch = 0.0;
    u32 faces = 0;
    std::vector<f32> densities;
    for (u32 m = 0; m < measures.meshes.size(); ++m) {
        const UvMeasures::Mesh& mesh = measures.meshes[m];
        const UvSelection* picks = ActiveUvPicks(scope.session).Find(m);
        // Through the measures' own numbering: a later edit renumbers islands,
        // and never a face.
        std::vector<u8> reached(mesh.islands.size(), 0);
        const auto reach = [&](std::span<const u32> of) {
            bool any = false;
            for (const u32 f : of)
                if (const u32 island = f < mesh.islandOfFace.size() ? mesh.islandOfFace[f] : wem::kInvalidIndex;
                    island < reached.size())
                    any = reached[island] = 1;
            return any;
        };
        const bool some = picks && reach(picks->faces.Items());
        for (usize i = 0; i < mesh.islands.size(); ++i) {
            const UvMeasures::Island& island = mesh.islands[i];
            if (some && !reached[i])
                continue;
            stretch += island.stretch;
            faces += island.faces;
            out.stretchWorst = std::max(out.stretchWorst, island.worst);
        }
        const wem::Mesh* view = ViewMesh(scope, m);
        std::fill(reached.begin(), reached.end(), u8{0});
        if (view && reach(SelectedFaces(scope, m, *view)))
            for (usize i = 0; i < mesh.islands.size(); ++i)
                if (reached[i] && mesh.islands[i].density > 0.0f)
                    densities.push_back(mesh.islands[i].density);
    }
    out.stretchMean = faces != 0 ? static_cast<f32>(stretch / faces) : 0.0f;
    if (!densities.empty()) {
        std::sort(densities.begin(), densities.end());
        out.density = densities[densities.size() / 2];
    }
    return out;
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

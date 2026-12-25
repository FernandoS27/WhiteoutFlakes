#pragma once

// What the element_*.cpp files of the edits share, element_edits.cpp first.
// Private to them.

#include "edit/element_edits.h"
#include "edit/element_selection.h"
#include "edit/geometry_edits.h"
#include "edit/live_symmetry.h"
#include "edit/mesh_pose.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/element_set.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/skinning/points.h>

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit::element_detail {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

inline constexpr f32 kDegrees = 3.14159265358979f / 180.0f;

wem::Model& ModelOf(EditSession& session);

/// @p list sorted, each once.
std::vector<u32> SortedUnique(std::vector<u32> list);

/// The faces a Topology tool runs over in @p mesh: at the Mesh level all of
/// @p view's, else the selected polygons.
geom::ElementSet JoinFaces(const ElementSelections& picks, u32 mesh, MeshLevel level, const wem::Mesh& view);

/// Every vertex of @p mesh's selection at @p level, whole points: what a move
/// takes and a weld merges. Kept until the selection or the mesh's shape changes.
std::vector<u32> VerticesOf(const ElementScope& scope, u32 mesh, MeshLevel level);

/// @p vertices with one a point, the first there: a crease's twins count once.
std::vector<u32> OnePerPoint(const skinning::PointTable& points, std::span<const u32> vertices);

/// The meshes a MOVE acts on: at an element level the ones with a selection at
/// it, and at the Mesh level the selected meshes themselves (§7.5). Only this
/// and `VerticesOf` know that the Mesh level has a selection at all; every
/// other command up there is the panel's or the Mesh overlay's.
std::vector<u32> MovedMeshes(const ElementScope& scope, MeshLevel level);

/// Every live face touching @p vertices.
std::vector<u32> FacesAround(const wem::Mesh& mesh, const std::vector<u32>& vertices);

/// Every mesh of @p written back as it was: a refused command writes nothing.
void Restore(EditSession& session, const std::vector<MeshGeometryEdit::Change>& written);

/// A command's meshes captured and each one's view written on its first edit,
/// or nothing written and the refusal.
ToolRefusal CaptureAndWrite(const ElementScope& scope, const std::vector<u32>& meshes,
                            std::vector<MeshGeometryEdit::Change>& written);

/// A press, journalled at once: the gesture opened and applied in one step,
/// so it is one entry with the same finish as a preview's Apply.
ToolRefusal Press(EditSession& session, LiveGesture gesture);

/// The level's own selection of @p mesh, as the library's set.
geom::ElementSet SelectionSetOf(const ElementSelections& picks, u32 mesh, MeshLevel level);

/// Caps each border loop one of @p edges lies on with one face, the caps
/// selected. @p wholeOnly skips a loop not every edge of which is in @p edges:
/// a sheet a slice crossed has an open border that is not the cut's.
geom::ModelPlan CapLoops(wem::Mesh& mesh, std::span<const u32> edges, bool wholeOnly);

/// The mesh @p made appended to the model, as its own change in @p edit: its
/// `before` is null, so undoing the entry takes it away again (§3.16). Made
/// from mesh @p from, it takes that mesh's `Section` channels and their keys
/// too -- its geoset alpha and visibility -- as a copy of its own (X17).
void AppendMesh(EditSession& session, MeshGeometryEdit& edit, wem::Mesh made, u32 from = wem::kInvalidIndex);

/// Every vertex of @p made bound to @p bone, or to the model's first BONE
/// when that is invalid: a geoset whose vertices name no bone is one the file
/// has no palette to write and the game has nothing to draw it with.
void BindWhole(const wem::Model& model, wem::Mesh& made, u32 bone);

/// @p vertices' places, once per point: a crack's twins do not weigh twice.
std::vector<Vector3f> PlacesOf(const wem::Mesh& mesh, const skinning::PointTable& points,
                               std::span<const u32> vertices);

/// Q2 over a command's meshes: one whose plan refused is put back as it was
/// and left out, counted as one part left; the rest go on as one step.
struct Tally {
    ToolRefusal said;
    wem::geom::ModelRefusal first = wem::geom::ModelRefusal::None;

    void Leave(EditSession& session, std::vector<MeshGeometryEdit::Change>& captured, usize i,
               wem::geom::ModelRefusal why) {
        wem::Model& model = ModelOf(session);
        if (captured[i].before && captured[i].mesh < model.meshes.size())
            model.meshes[captured[i].mesh] = *captured[i].before;
        captured.erase(captured.begin() + static_cast<std::ptrdiff_t>(i));
        Count(1, why);
        if (first == wem::geom::ModelRefusal::None)
            first = why;
    }
    /// The parts a plan itself left (Collapse, Chamfer's border edges).
    void Done(const wem::geom::ModelPlan& plan) {
        if (plan.kept > 0 && plan.keptBecause != wem::geom::ModelRefusal::None)
            Count(plan.kept, plan.keptBecause);
    }
    void Count(u32 parts, wem::geom::ModelRefusal why) {
        said.kept += parts;
        if (!said.keptKey)
            said.keptKey = RefusalKey(why);
    }
    /// The run's result: the press's own, with what was left.
    ToolRefusal With(ToolRefusal pressed) const {
        pressed.kept = said.kept;
        pressed.keptKey = said.keptKey;
        return pressed;
    }
};

/// The copies a tool runs on beside the source's selection under Live
/// Symmetry. The entry is mirrored as it is committed whatever a tool did; what
/// it does to the copies is what shows until then.
enum class Twins : u8 {
    None,
    /// Where the selection meets a seam: a region that crosses it is one region,
    /// with no side of its own there.
    AtSeam,
    Both, ///< Always: a preview.
};

/// @p plan run on @p document, which is @p mesh, over @p set and its @p twins,
/// their motions mirrored; over @p set alone where that refuses.
template <class Plan>
geom::ModelPlan PlanWithTwins(EditSession& session, u32 mesh, wem::Mesh& document, const geom::ElementSet& set,
                              Twins twins, Plan&& plan) {
    const std::optional<geom::SymmetryLayout> layout =
        twins == Twins::None ? std::nullopt : SymmetryIn(session, mesh, document);
    if (!layout || (twins == Twins::AtSeam && !MeetsSeam(document, *layout, set)))
        return plan(document, set);
    const wem::Mesh was = document;
    geom::ModelPlan made = plan(document, geom::WithCopies(document, *layout, set));
    if (made.refused() || (twins == Twins::AtSeam && made.changed == 0)) {
        document = was;
        return plan(document, set);
    }
    MirrorPlan(session, mesh, document, made);
    return made;
}

/// A press over @p meshes: each captured and written, @p set taken from it and
/// @p plan run on that, and all of it one entry. A mesh that refuses is left
/// as it was (Q2); every one refusing, nothing is written.
template <class Set, class Plan>
ToolRefusal PressOver(const ElementScope& scope, MeshLevel level, const std::vector<u32>& meshes, bool renumbers,
                      Set&& set, Plan&& plan, Twins twins = Twins::AtSeam) {
    EditSession& session = scope.session;
    if (meshes.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    LiveGesture gesture;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    gesture.renumbers = renumbers;
    const ToolRefusal written = CaptureAndWrite(scope, meshes, gesture.captured);
    if (written.Refused())
        return written;
    wem::Model& model = ModelOf(session);
    Tally tally;
    for (usize i = 0; i < gesture.captured.size();) {
        const u32 mesh = gesture.captured[i].mesh;
        wem::Mesh& document = model.meshes[mesh];
        const geom::ElementSet elements = set(gesture.selectionBefore, mesh, document);
        wem::geom::ModelPlan made = PlanWithTwins(session, mesh, document, elements, twins, plan);
        if (made.refused()) {
            tally.Leave(session, gesture.captured, i, made.refusal);
            continue;
        }
        tally.Done(made);
        gesture.plans.push_back(std::move(made));
        ++i;
    }
    if (gesture.plans.empty())
        return {.model = tally.first};
    return tally.With(Press(session, std::move(gesture)));
}

/// An element press over `SelectedMeshes`: the level's own selection of each.
template <class Plan>
ToolRefusal PressOverSelection(const ElementScope& scope, MeshLevel level, bool renumbers, Plan&& plan,
                               Twins twins = Twins::AtSeam) {
    scope.session.Settle();
    return PressOver(
        scope, level, SelectedMeshes(scope, level), renumbers,
        [&](const ElementSelections& picks, u32 mesh, wem::Mesh&) {
            return SelectionSetOf(picks, mesh, level);
        },
        std::forward<Plan>(plan), twins);
}

/// A tool with an amount, opened as a preview over the meshes with a selection
/// at @p level (§5.4 step 1), or re-planned when one of the same tool is
/// already open (step 3). A refusal writes nothing and cancels neither.
/// @p plan is handed the mesh, its index and the level's selection of it, which
/// is with its twins under Live Symmetry.
template <class Plan>
ToolRefusal OpenAmountTool(const ElementScope& scope, MeshLevel level, LiveTool tool, Plan&& plan,
                           Twins twins = Twins::Both) {
    EditSession& session = scope.session;
    wem::Model& model = ModelOf(session);
    const auto planned = [&](wem::Mesh& document, u32 mesh, const ElementSelections& picks) {
        return PlanWithTwins(session, mesh, document, SelectionSetOf(picks, mesh, level), twins,
                             [&](wem::Mesh& target, const geom::ElementSet& set) { return plan(target, mesh, set); });
    };
    if (LiveGesture* open = session.LiveToChange(); open && open->tool == tool) {
        // Planned over the captured meshes; a refusal puts back what the
        // preview showed, and the preview stays open at its amount (AMT-1).
        const f32 amount = open->amount;
        std::vector<wem::Mesh> shown;
        std::vector<wem::geom::ModelPlan> plans;
        for (const MeshGeometryEdit::Change& change : open->captured) {
            wem::Mesh& document = model.meshes[change.mesh];
            shown.push_back(document);
            document = *change.before;
            if (!geom::IsModelled(document))
                geom::PrepareForModelling(document);
            document.ensureConnectivity();
            wem::geom::ModelPlan made = planned(document, change.mesh, open->selectionBefore);
            if (made.refused()) {
                for (usize i = 0; i < shown.size(); ++i)
                    model.meshes[open->captured[i].mesh] = std::move(shown[i]);
                return {.model = made.refusal};
            }
            plans.push_back(std::move(made));
        }
        open->plans = std::move(plans);
        for (const MeshGeometryEdit::Change& change : open->captured)
            session.NoteLiveReshape(change.mesh);
        SetLiveAmount(session, amount);
        return {};
    }
    session.Settle();
    const std::vector<u32> meshes = SelectedMeshes(scope, level);
    if (meshes.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    LiveGesture gesture;
    gesture.tool = tool;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    const ToolRefusal written = CaptureAndWrite(scope, meshes, gesture.captured);
    if (written.Refused())
        return written;
    Tally tally;
    for (usize i = 0; i < gesture.captured.size();) {
        const u32 mesh = gesture.captured[i].mesh;
        wem::geom::ModelPlan made = planned(model.meshes[mesh], mesh, gesture.selectionBefore);
        if (made.refused()) {
            tally.Leave(session, gesture.captured, i, made.refusal);
            continue;
        }
        tally.Done(made);
        gesture.plans.push_back(std::move(made));
        ++i;
    }
    if (gesture.plans.empty()) {
        session.ElementPicksToChange() = gesture.selectionBefore;
        return {.model = tally.first};
    }
    session.BeginLive(std::move(gesture), /*reshaped=*/true);
    return tally.said;
}

/// What a Shift-transform makes of a mesh: the mesh, its index, and the
/// level's selection of it.
using ClonePlan = std::function<geom::ModelPlan(wem::Mesh&, u32, const geom::ElementSet&)>;

/// The Shift-transforms' one start (§5.3): a MOVE gesture whose plans are
/// @p plan's -- everything that treats a move as the gizmo's rather than a
/// caddy's is then already right for it, and its Apply finishes the plans and
/// selects their output as any tool's -- with @p drag holding the plans' movers
/// as its points and @p kind saying how the frames drive them.
ToolRefusal BeginCloneDrag(const ElementScope& scope, MeshLevel level, MoveDrag& drag, DragKind kind,
                           u32 primaryMesh, u32 primaryVertex, const ClonePlan& plan,
                           Twins twins = Twins::Both);

} // namespace whiteout::flakes::edit::element_detail

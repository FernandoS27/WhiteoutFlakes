#include "edit/element_refresh.h"

#include "edit/element_pick.h"
#include "edit/skin_print.h"
#include "edit/uv_edit.h"

#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/deform.h>

namespace whiteout::flakes::edit {

ElementViews& SessionElementViews(EditSession& session) {
    ElementViews* views = session.ElementCache().Get<ElementViews>();
    return views ? *views : session.ElementCache().Set(new ElementViews());
}

RefreshOutcome RefreshElementViews(EditSession& session, ElementViews& views, std::span<const u8> offered,
                                   const RefreshOptions& options) {
    RefreshOutcome outcome;
    wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 meshCount = static_cast<u32>(model.meshes.size());
    // A merge or its undo renumbered the meshes: every view is of a mesh that
    // may have moved, and so is every selection (§4.3).
    if (views.meshNumbering != session.MeshNumbering()) {
        views = ElementViews{};
        views.meshNumbering = session.MeshNumbering();
        session.ElementPicksToChange() = ElementSelections{};
        outcome.changed = true;
    }
    views.views.resize(meshCount);
    views.pending.resize(meshCount);
    views.preparing.resize(meshCount, 0);
    views.wanted.resize(meshCount);
    // The skin prints, which the weld reads, once per generation.
    if (views.printGeneration != session.Generation() || views.prints.size() != meshCount) {
        const u64 skeleton = SkeletonPrint(model.nodes);
        views.prints.resize(meshCount);
        views.seen.resize(meshCount);
        views.contents.resize(meshCount, 0);
        for (u32 m = 0; m < meshCount; ++m) {
            const wem::Mesh& mesh = model.meshes[m];
            views.prints[m] = SkinPrint(mesh, skeleton, session.TopologyNumbering(m));
            // A modelled mesh has no copy to fall behind.
            if (wem::geom::IsModelled(mesh)) {
                views.seen[m] = {};
            } else if (!wem::SameReflected(mesh, views.seen[m])) {
                views.seen[m] = mesh;
                ++views.contents[m];
            }
        }
        views.printGeneration = session.Generation();
    }
    // A view made again keeps its mesh's selection only where §4.3 says so.
    const auto stampedAt = [&](u32 m, const ViewKey& key) {
        return session.SelectionStamp(m) == std::pair<u32, u32>{key.topology, key.positions};
    };
    const auto made = [&](u32 m, const PreparedMesh* had, const ViewKey& key, bool modelled) {
        // The UV selection is in the view's numbering too, and keeps it by the
        // same rule (EDIT_MODE_UV_DESIGN.md §11.3).
        if (!had || !SelectionSurvives(had->key, key, modelled, stampedAt(m, key))) {
            session.ElementPicksToChange().Of(m).Clear();
            session.UvPicksToChange().Of(m).Clear();
        }
        outcome.changed = true;
    };
    for (u32 m = 0; m < meshCount && m < offered.size(); ++m) {
        if (!offered[m])
            continue;
        const ViewKey key{session.MeshNumbering(), session.TopologyNumbering(m), session.PositionNumbering(m),
                          views.prints[m], views.contents[m]};
        views.wanted[m] = key;
        std::unique_ptr<PreparedMesh>& have = views.views[m];
        if (have && have->key == key)
            continue;
        wem::Mesh& document = model.meshes[m];
        // A live drag moved only positions: the cast is refit and the point
        // table kept, since the drag's points were fixed at its start (§4.2).
        // So did a step that kept the actor (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md
        // §4.3), whose points are joined again where they now stand. A first
        // edit wrote the view's copy, and takes the view with it.
        if (have && wem::geom::IsModelled(document) && have->key.meshNumbering == key.meshNumbering) {
            const bool taken = TakeOver(*have, document);
            if (taken || (!have->copy && have->key.topology == key.topology && have->key.skinPrint == key.skinPrint)) {
                RefitElementCast(have->cast, document);
                if (!session.HasLive() && !have->joins.follow(have->points, document))
                    have->points = wem::skinning::BuildPointTable(document, &have->joins);
                have->key = key;
                have->posedAt = 0;
                outcome.changed |= taken;
                continue;
            }
        }
        if (wem::geom::IsModelled(document)) {
            // Its own view, at once: nothing is prepared.
            std::unique_ptr<PreparedMesh> had = std::move(have);
            have = std::make_unique<PreparedMesh>(ModelledView(document, key));
            if (had && had->key.meshNumbering == key.meshNumbering)
                have->origin = had->origin;
            made(m, had.get(), key, true);
            continue;
        }
        // The file's mesh again, a first edit undone or given back before the
        // view followed it: it has been prepared.
        if (have && have->PreparedOf(document)) {
            const PreparedMesh had{.key = have->key};
            const bool swapped = !have->copy;
            if (swapped)
                GiveBack(*have);
            have->key = key;
            if (swapped)
                made(m, &had, key, false);
            continue;
        }
        // Unmodelled: the view's numbering is the weld's, so a selection in it
        // survives only an unmoved key (§4.3).
        // A command does not wait for a task's: it makes its own, and the
        // task's is dropped when it lands.
        if (views.preparing[m] && views.pending[m] == key && !options.prepareNow) {
            outcome.preparing = true;
            continue;
        }
        if (document.faceSet().faceCount() < options.taskFaces || options.prepareNow) {
            std::unique_ptr<PreparedMesh> had = std::move(have);
            have = std::make_unique<PreparedMesh>(PrepareView(document, key));
            made(m, had.get(), key, false);
            views.preparing[m] = 0;
            views.pending[m] = {};
            ++outcome.prepared;
            continue;
        }
        views.preparing[m] = 1;
        views.pending[m] = key;
        outcome.preparing = true;
        outcome.deferred.emplace_back(m, key);
    }
    // Every cast at the pose asked for (mesh_pose.h): posed where one is up,
    // back at rest where none is. A view made or refit above stands at rest.
    const u64 want = options.pose && !options.pose->Rest() ? options.pose->key : 0;
    for (u32 m = 0; m < views.views.size(); ++m) {
        PreparedMesh* view = views.views[m].get();
        if (!view || view->posedAt == want)
            continue;
        const wem::Mesh& mesh = view->View(model, m);
        if (want != 0)
            RefitElementCast(view->cast, wem::skinning::DeformMesh(mesh, options.pose->skin));
        else
            RefitElementCast(view->cast, mesh);
        view->posedAt = want;
    }
    return outcome;
}

bool AdoptPreparedView(EditSession& session, ElementViews& views, u32 mesh, const ViewKey& key,
                       PreparedMesh view) {
    if (mesh >= views.preparing.size() || !(views.pending[mesh] == key))
        return false;
    views.preparing[mesh] = 0;
    // Made for a key that has moved since: dropped, and the next refresh asks again.
    if (!(views.wanted[mesh] == key))
        return false;
    std::unique_ptr<PreparedMesh> had = std::move(views.views[mesh]);
    views.views[mesh] = std::make_unique<PreparedMesh>(std::move(view));
    const bool stamped = session.SelectionStamp(mesh) == std::pair<u32, u32>{key.topology, key.positions};
    if (!had || !SelectionSurvives(had->key, key, false, stamped)) {
        session.ElementPicksToChange().Of(mesh).Clear();
        session.UvPicksToChange().Of(mesh).Clear();
    }
    return true;
}

} // namespace whiteout::flakes::edit

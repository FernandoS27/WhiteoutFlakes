// G17, the actor's half (EDIT_MODE_MESH_PLAN.md R1): geoset marks are state
// read by id at draw time and repack nothing, and a host's tint override lands
// on its geoset by id after the source's states. Device-free: a bare actor.

#include <catch2/catch_test_macros.hpp>

#include "core/mesh_overlay.h"
#include "renderer/animation/actor_eval_context.h"
#include "renderer/model/model_instance.h"

#include <iterator>
#include <span>
#include <vector>

using namespace whiteout::flakes;
namespace core = whiteout::flakes::renderer::core;
namespace model = whiteout::flakes::renderer::model;

TEST_CASE("Geoset marks replace and sort and merge and repack nothing", "[marks]") {
    model::RenderModel rm;
    const u64 revision = rm.overlay.revision;
    const std::vector<core::GeosetMark> marks = {{3, core::kMeshElementSelected},
                                                 {1, core::kMeshElementHovered},
                                                 {3, core::kMeshElementHovered},
                                                 {2, 0}};
    CHECK(rm.SetGeosetMarks(marks));
    REQUIRE(rm.geosetMarks.size() == 2);
    CHECK(rm.geosetMarks[0] == core::GeosetMark{1, core::kMeshElementHovered});
    CHECK(rm.geosetMarks[1] ==
          core::GeosetMark{3, core::kMeshElementSelected | core::kMeshElementHovered});
    // A mark is a constant the overlay writes per draw, not a packed state.
    CHECK(rm.overlay.revision == revision);
    CHECK(rm.overlay.states.empty());

    // The host hands the same set every frame: nothing moves.
    CHECK_FALSE(rm.SetGeosetMarks(marks));
    CHECK(rm.SetGeosetMarks({}));
    CHECK(rm.geosetMarks.empty());
    CHECK(rm.overlay.revision == revision);
}

TEST_CASE("A tint override lands on its geoset by id and not by position", "[marks]") {
    model::Actor actor;
    // Uploaded out of id order, as a re-upload may leave them.
    for (const i32 id : {5, 2, 9}) {
        model::GPUGeoset geo;
        geo.geosetId = id;
        actor.render.gpuGeosets.push_back(std::move(geo));
    }
    FrameState state;
    state.geosetAlphas = {0.1f, 0.2f, 0.3f};
    state.geosetColors = {{0.1f, 0.1f, 0.1f}, {0.2f, 0.2f, 0.2f}, {0.3f, 0.3f, 0.3f}};
    const renderer::animation::ActorEvalContext ctx;

    // None: every geoset is as the source wrote it, positionally.
    actor.ApplyFrameState(state, 0, ctx);
    for (usize i = 0; i < 3; ++i) {
        CHECK(actor.render.gpuGeosets[i].geosetAlpha == state.geosetAlphas[i]);
        CHECK(actor.render.gpuGeosets[i].geosetColor == state.geosetColors[i]);
    }

    // Geoset id 2 is the second GPU geoset, and only it moves.
    actor.geosetTintOverrides = {{2, {1.0f, 0.0f, 0.0f}, 0.75f}};
    actor.ApplyFrameState(state, 0, ctx);
    CHECK(actor.render.gpuGeosets[1].geosetColor == Vector3f(1.0f, 0.0f, 0.0f));
    CHECK(actor.render.gpuGeosets[1].geosetAlpha == 0.75f);
    CHECK(actor.render.gpuGeosets[0].geosetAlpha == 0.1f);
    CHECK(actor.render.gpuGeosets[2].geosetAlpha == 0.3f);
    CHECK(actor.render.gpuGeosets[2].geosetColor == state.geosetColors[2]);

    // An id the actor lacks overrides nothing.
    actor.geosetTintOverrides = {{7, {0.0f, 1.0f, 0.0f}, 0.0f}};
    actor.ApplyFrameState(state, 0, ctx);
    for (usize i = 0; i < 3; ++i)
        CHECK(actor.render.gpuGeosets[i].geosetAlpha == state.geosetAlphas[i]);
}

// ---------------------------------------------------------------------------
// Per-geoset revisions (EDIT_MODE_SKIN_DESIGN.md §4.5, EDIT_MODE_SKIN_PLAN C15)
// ---------------------------------------------------------------------------

TEST_CASE("A state change stamps its own geoset and forgets an empty one", "[marks][skin]") {
    model::RenderModel rm;
    const u64 start = rm.overlay.revision;
    // Nobody has touched anything: no geoset repacks, whatever its buffer says.
    CHECK(rm.overlay.RevisionOf(3) == 0u);

    const u64 stamped = rm.overlay.Touch(3);
    CHECK(stamped > start);
    CHECK(rm.overlay.RevisionOf(3) == stamped);
    // And geoset 7 is where it was: selecting in one geoset used to repack
    // every drawn geoset of the actor, about 2 MB for the HD footman.
    CHECK(rm.overlay.RevisionOf(7) == 0u);
    CHECK(rm.overlay.Touch(7) > stamped);
    CHECK(rm.overlay.RevisionOf(3) == stamped);

    // An entry whose states all cleared is forgotten, so "does any actor have
    // marked elements" goes back to false: the frame that asks
    // (`marksWanted`) sees an empty map, not an empty vector.
    const u32 ids[] = {1};
    core::SetMeshElementFlags(rm.overlay.states[3], core::MeshElementKind::Vertex, 4, ids,
                              core::kMeshElementSelected, core::kMeshElementSelected);
    rm.overlay.Forget(3);
    CHECK_FALSE(rm.overlay.states.empty()); // still selected
    CHECK(rm.overlay.anyMarked);
    core::SetMeshElementFlags(rm.overlay.states[3], core::MeshElementKind::Vertex, 4, ids,
                              core::kMeshElementSelected, 0);
    rm.overlay.Forget(3);
    CHECK(rm.overlay.states.empty());
    CHECK_FALSE(rm.overlay.anyMarked);

    // A locked or flagged point is an element state the overlay draws a dot
    // for, and no mark at all: the entry stays, and the frame is not asked for
    // the marks style because of it.
    core::SetMeshElementFlags(rm.overlay.states[5], core::MeshElementKind::Vertex, 4, ids,
                              core::kMeshElementLocked, core::kMeshElementLocked);
    rm.overlay.Forget(5);
    CHECK_FALSE(rm.overlay.states.empty());
    CHECK_FALSE(rm.overlay.anyMarked);
}

// ---------------------------------------------------------------------------
// The modelling levels (EDIT_MODE_MODELLING_PLAN.md MR1)
// ---------------------------------------------------------------------------

TEST_CASE("A clear with no later set turns the marks style off", "[marks][modelling]") {
    // C35: the clear once left `anyMarked` on, so a cleared selection kept
    // asking for the marks style for the rest of the session.
    model::RenderModel rm;
    const u32 ids[] = {1};
    core::SetMeshElementFlags(rm.overlay.states[3], core::MeshElementKind::Edge, 4, ids,
                              core::kMeshElementSelected, core::kMeshElementSelected);
    core::SetMeshElementFlags(rm.overlay.states[4], core::MeshElementKind::Vertex, 4, ids,
                              core::kMeshElementSelected | core::kMeshElementLocked,
                              core::kMeshElementSelected | core::kMeshElementLocked);
    rm.overlay.Forget(3);
    REQUIRE(rm.overlay.anyMarked);
    const u64 before = rm.overlay.revision;

    rm.overlay.Clear(core::kMeshElementSelected);
    CHECK_FALSE(rm.overlay.anyMarked);
    // The edge-only geoset had nothing left and is forgotten; the locked point
    // keeps its entry. Both repack.
    CHECK(rm.overlay.states.count(3) == 0);
    REQUIRE(rm.overlay.states.count(4) == 1);
    CHECK(rm.overlay.states[4].vertices[1] == core::kMeshElementLocked);
    CHECK(rm.overlay.RevisionOf(3) > before);
    CHECK(rm.overlay.RevisionOf(4) > before);
}

TEST_CASE("A display or a hover asks for the marks style and a hover repacks nothing",
          "[marks][modelling]") {
    model::RenderModel rm;
    const u64 revision = rm.overlay.revision;

    const u32 faces[] = {2, 5};
    CHECK(rm.overlay.SetHover(6, core::MeshElementKind::Face, faces));
    CHECK(rm.overlay.anyMarked);
    CHECK(rm.overlay.Hovers(6));
    CHECK_FALSE(rm.overlay.Hovers(5));
    // The hover lives in the constant buffer: no geoset repacks for it.
    CHECK(rm.overlay.revision == revision);
    CHECK(rm.overlay.states.empty());
    CHECK_FALSE(rm.overlay.SetHover(6, core::MeshElementKind::Face, faces));
    CHECK(rm.overlay.SetHover(6, core::MeshElementKind::Face, {}));
    CHECK_FALSE(rm.overlay.Hovers(6));
    CHECK_FALSE(rm.overlay.anyMarked);
    CHECK(rm.overlay.revision == revision);

    // More than the constant buffer holds keeps the first of them.
    std::vector<u32> many(100);
    for (u32 i = 0; i < 100; ++i)
        many[i] = i;
    rm.overlay.SetHover(1, core::MeshElementKind::Vertex, many);
    CHECK(rm.overlay.hoverIds.size() == core::kMeshHoverMax);
    rm.overlay.SetHover(1, core::MeshElementKind::Vertex, {});

    // A polygon's outline rides beside its face, in the room the ids leave;
    // a change of the outline alone is a change, and no hover keeps none.
    const u32 face[] = {7};
    const u32 edges[] = {3, 4, 9};
    CHECK(rm.overlay.SetHover(6, core::MeshElementKind::Face, face, edges));
    CHECK(rm.overlay.hoverOutline == std::vector<u32>{3, 4, 9});
    CHECK_FALSE(rm.overlay.SetHover(6, core::MeshElementKind::Face, face, edges));
    CHECK(rm.overlay.SetHover(6, core::MeshElementKind::Face, face));
    CHECK(rm.overlay.hoverOutline.empty());
    rm.overlay.SetHover(6, core::MeshElementKind::Face, std::span<const u32>(many).first(62), edges);
    CHECK(rm.overlay.hoverOutline.size() == 2);
    CHECK(rm.overlay.SetHover(6, core::MeshElementKind::Face, {}, edges));
    CHECK(rm.overlay.hoverOutline.empty());
    CHECK_FALSE(rm.overlay.Hovers(6));

    // A display, sorted by id and found by it.
    const core::GeosetElementDisplay display[] = {{.geosetId = 9, .cage = true},
                                                  {.geosetId = 2, .dots = true, .xray = true}};
    CHECK(rm.overlay.SetDisplay(display));
    CHECK(rm.overlay.anyMarked);
    REQUIRE(rm.overlay.DisplayOf(2) != nullptr);
    CHECK(rm.overlay.DisplayOf(2)->xray);
    REQUIRE(rm.overlay.DisplayOf(9) != nullptr);
    CHECK(rm.overlay.DisplayOf(9)->cage);
    CHECK(rm.overlay.DisplayOf(4) == nullptr);
    // The host hands the same set every frame: nothing moves.
    CHECK_FALSE(rm.overlay.SetDisplay(display));
    CHECK(rm.overlay.revision == revision);
    CHECK(rm.overlay.SetDisplay({}));
    CHECK_FALSE(rm.overlay.anyMarked);
}

TEST_CASE("Face ids are held by geoset id and repack that geoset alone", "[marks][modelling]") {
    model::RenderModel rm;
    const u32 ids[] = {0, 0, 1};
    // Before any upload: held, and the geoset stamped so its first pack reads them.
    CHECK(rm.overlay.SetFaceIds(4, ids));
    const u64 stamped = rm.overlay.RevisionOf(4);
    CHECK(stamped > 0u);
    CHECK(rm.overlay.RevisionOf(3) == 0u);
    CHECK_FALSE(rm.overlay.SetFaceIds(4, ids));
    CHECK(rm.overlay.RevisionOf(4) == stamped);
    const u32 joined[] = {0, 0, 0};
    CHECK(rm.overlay.SetFaceIds(4, joined));
    CHECK(rm.overlay.RevisionOf(4) > stamped);
    CHECK(rm.overlay.faceIds[4] == std::vector<u32>(std::begin(joined), std::end(joined)));
    // Face ids draw no mark by themselves.
    CHECK_FALSE(rm.overlay.anyMarked);
}

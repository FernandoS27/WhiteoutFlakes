// The live skin's decision half (EDIT_MODE_SKIN_DESIGN.md §11.6, gate S5):
// which palette slot each node is in, and what the bone stream then holds.
// Device-free — the upload is `RenderService::SetGeosetSkin`'s.

#include <catch2/catch_test_macros.hpp>

#include "animation/live_skin.h"

#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer;

namespace {

model::VertexInfluence Bind(std::initializer_list<std::pair<i32, f32>> lanes) {
    model::VertexInfluence out;
    for (i32 k = 0; k < 4; ++k) {
        out.boneIdx[k] = 0;
        out.weight[k] = 0.0f;
    }
    i32 k = 0;
    for (const auto& [node, weight] : lanes) {
        out.boneIdx[k] = node;
        out.weight[k] = weight;
        ++k;
    }
    return out;
}

/// An actor's skinning data with one geoset of `vertices` vertices.
animation::SkinningData Data(i32 nodeCount, i32 vertices, bool pathA,
                             std::vector<i32> subset = {}) {
    animation::SkinningData data;
    data.nodeCount = nodeCount;
    data.usesPerActorPalette = pathA;
    data.geosetWeights[3].vertices.resize(static_cast<usize>(vertices));
    if (!pathA) {
        animation::GeosetPaletteLayout layout;
        layout.subsetNodeIndices = std::move(subset);
        data.geosetLayouts[3] = std::move(layout);
    }
    return data;
}

} // namespace

TEST_CASE("live skin: path A sends the node itself", "[skin][liveskin]") {
    const animation::SkinningData data = Data(40, 2, /*pathA=*/true);
    const std::vector<model::VertexInfluence> influences{Bind({{7, 1.0f}}),
                                                         Bind({{9, 0.5f}, {11, 0.5f}})};
    const auto plan = animation::PlanGeosetSkin(data, 3, influences);
    REQUIRE(plan.has_value());
    REQUIRE(plan->vertices.size() == 2u);
    CHECK(plan->vertices[0].boneIdx[0] == 7);
    CHECK(plan->vertices[1].boneIdx[0] == 9);
    CHECK(plan->vertices[1].boneIdx[1] == 11);
    // And the stream: the bytes sum to 255, as the input stage divides them.
    REQUIRE(plan->stream.size() == 2u);
    CHECK(plan->stream[0].weights[0] == 255);
    CHECK(plan->stream[0].indices[0] == 7);
    const i32 total = plan->stream[1].weights[0] + plan->stream[1].weights[1] +
                      plan->stream[1].weights[2] + plan->stream[1].weights[3];
    CHECK(total == 255);
}

TEST_CASE("live skin: path B looks the node up in the geoset's subset",
          "[skin][liveskin]") {
    const animation::SkinningData data = Data(40, 1, /*pathA=*/false, {4, 7, 12});
    const auto inside = animation::PlanGeosetSkin(data, 3, std::vector{Bind({{7, 1.0f}})});
    REQUIRE(inside.has_value());
    CHECK(inside->vertices[0].boneIdx[0] == 1); // the subset's index, not the node
    CHECK(inside->stream[0].indices[0] == 1);

    // A node the spawn did not put in this geoset's palette cannot be sent:
    // the caller waits for the rebuild rather than binding the wrong bone.
    const auto outside = animation::PlanGeosetSkin(data, 3, std::vector{Bind({{9, 1.0f}})});
    CHECK_FALSE(outside.has_value());
}

TEST_CASE("live skin: what it refuses", "[skin][liveskin]") {
    const animation::SkinningData data = Data(10, 2, /*pathA=*/true);
    // A geoset the actor does not have.
    CHECK_FALSE(animation::PlanGeosetSkin(data, 5, std::vector{Bind({{1, 1.0f}})}).has_value());
    // A vertex count that disagrees: half a geoset is worse than none.
    CHECK_FALSE(animation::PlanGeosetSkin(data, 3, std::vector{Bind({{1, 1.0f}})}).has_value());
    // A node outside the hierarchy.
    const std::vector<model::VertexInfluence> bad{Bind({{99, 1.0f}}), Bind({{1, 1.0f}})};
    CHECK_FALSE(animation::PlanGeosetSkin(data, 3, bad).has_value());
}

TEST_CASE("live skin: an empty lane names slot 0", "[skin][liveskin]") {
    // A lane with no weight contributes nothing, and a slot that does not
    // exist would: `PackBoneVertex` clamps, and the palette may be short.
    const animation::SkinningData data = Data(4, 1, /*pathA=*/true);
    const auto plan = animation::PlanGeosetSkin(data, 3, std::vector{Bind({{2, 1.0f}})});
    REQUIRE(plan.has_value());
    CHECK(plan->vertices[0].boneIdx[1] == 0);
    CHECK(plan->vertices[0].weight[1] == 0.0f);
    CHECK(plan->stream[0].weights[1] == 0);
}

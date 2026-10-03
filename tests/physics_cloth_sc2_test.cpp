// G-C3 (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §15): the host the editor runs a
// document's cloths on, against StarCraft II's own stage (`sc2_cloth.cpp`). A
// shipped cloth is read from the storage, opened as a document, and both are
// stepped 90 frames of 16 ms at the bind pose; their particles' frames match
// as G-P2 matches a round trip's, within 0.01.
//
// Hidden: it reads the StarCraft II storage. WDX_CLOTH_HOST_MODELS names the
// files (comma-separated, lower case); by default three heroes' capes.

#include "export/cloth_host.h"
#include "io/file_content_provider.h"
#include "io/m3/m3_model_adapter.h"
#include "renderer/profiles/sc2_heroes/sc2_cloth.h"
#include "whiteout/flakes/pose_stage.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/nodes/node.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace sc2 = whiteout::flakes::renderer::profiles::sc2_heroes;
using whiteout::flakes::renderer::animation::PoseStageContext;
using whiteout::flakes::renderer::animation::PoseStageList;
using whiteout::flakes::renderer::model::FrameState;

namespace {

std::string Lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::vector<std::string> Wanted() {
    const char* named = std::getenv("WDX_CLOTH_HOST_MODELS");
    std::string list = named && *named ? named
                                       : "storm_hero_kaelthas_base.m3,storm_hero_kingleoric_base.m3,"
                                         "storm_hero_jaina_base.m3";
    std::vector<std::string> out;
    std::stringstream stream(list);
    for (std::string item; std::getline(stream, item, ',');)
        if (!item.empty())
            out.push_back(Lower(item));
    return out;
}

// The document is in WEM's basis, the stage in SC2's: `M3Converter` turns
// (x, y, z) into (-y, x, z). These undo it, as `m3_physics.cpp` does.
Vector3f Unrebase(const Vector3f& v) {
    return {v.y, -v.x, v.z};
}

Matrix44f Unrebase(const Matrix44f& m) {
    Matrix44f cols = m;
    for (int r = 0; r < 4; ++r) {
        cols.data[r][0] = m.data[r][1];
        cols.data[r][1] = -m.data[r][0];
    }
    Matrix44f out = cols;
    for (int c = 0; c < 4; ++c) {
        out.data[0][c] = cols.data[1][c];
        out.data[1][c] = -cols.data[0][c];
    }
    return out;
}

/// The largest difference between two frames' rows.
f32 FrameDelta(const Matrix44f& a, const Matrix44f& b) {
    f32 worst = 0.0f;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 3; ++c)
            worst = std::max(worst, std::abs(a.data[r][c] - b.data[r][c]));
    return worst;
}

} // namespace

TEST_CASE("G-C3 the host runs a shipped cloth as StarCraft II's stage does", "[.cloth-host-sc2]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    REQUIRE(provider.HasCasc());
    const std::vector<std::string> wanted = Wanted();
    std::vector<std::string> paths;
    for (const std::string& path : provider.ListFiles("", true)) {
        const std::string lower = Lower(path);
        for (const std::string& name : wanted)
            if (lower.size() >= name.size() && lower.compare(lower.size() - name.size(), name.size(), name) == 0 &&
                lower.find("/") != std::string::npos)
                paths.push_back(path);
    }
    REQUIRE_FALSE(paths.empty());

    u32 compared = 0;
    for (const std::string& path : paths) {
        INFO(path);
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        REQUIRE(bytes.has_value());
        m3::Parser parser;
        const m3::Model model = parser.parse(std::span<const u8>(bytes->data(), bytes->size()));
        const sc2::Sc2ClothBuild build = sc2::Sc2BuildCloth(model);
        if (build.pieces.size() != 1)
            continue;

        // The game's stage, at the bind pose.
        io::M3ModelAdapter adapter(model);
        PoseStageList stages;
        adapter.CreatePoseStages(stages);
        const auto skeleton = adapter.GetSkeleton();
        PoseRequest request;
        FrameState fs = adapter.Evaluate(request);
        PoseStageContext ctx;
        ctx.nodeParents = skeleton.nodeParents;
        ctx.frameDtMs = 16;

        // The host, on the document the model opens as.
        const wem::Result<wem::Document> document = wem::M3Converter{}.fromM3(model);
        REQUIRE(document.ok());
        ClothHost host;
        REQUIRE(host.Build(*document.value, 0));
        REQUIRE(host.States().size() == 1u);
        const wem::NodeTree& tree = document.value->models[0].nodes;
        std::vector<Matrix44f> frames;
        for (u32 n = 0; n < tree.size(); ++n)
            frames.push_back(wem::ToMatrix(tree.worldBind(n)));

        const sc2::Sc2ClothPiece& piece = build.pieces[0];
        const std::size_t first = model.bones.size() + piece.firstParticle;
        f32 worst = 0.0f;
        for (int frame = 0; frame < 90; ++frame) {
            for (auto& stage : stages)
                stage->Run(fs, ctx);
            host.Step(frames, 0.016f, {});
            const ClothState& state = host.States()[0];
            REQUIRE(state.rest.size() == piece.particleCount);
            for (std::size_t k = 0; k < piece.particleCount; ++k) {
                // Matched by rest, back in StarCraft II's basis.
                std::size_t j = 0;
                for (std::size_t i = 1; i < state.rest.size(); ++i)
                    if ((Unrebase(state.rest[i]) - piece.restPositions[k]).length() <
                        (Unrebase(state.rest[j]) - piece.restPositions[k]).length())
                        j = i;
                REQUIRE((Unrebase(state.rest[j]) - piece.restPositions[k]).length() < 1e-3f);
                worst = std::max(worst, FrameDelta(Unrebase(state.frames[j]), fs.boneWorldMatrices[first + k]));
            }
        }
        WARN(path << ": " << piece.particleCount << " particles, worst frame delta " << worst << " over 90 frames");
        CHECK(worst < 0.01f);
        ++compared;
    }
    CHECK(compared > 0u);
}

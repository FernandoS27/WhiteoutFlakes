// ============================================================================
// G-M's census (EDIT_MODE_PHYSICS_REDESIGN.md §2.1): what StarCraft II's and
// Heroes' shipped rigid bodies are made of.
//
// Hidden, by hand, against the installs: every .m3 the StarCraft II product's
// storages list -- both games' roots -- read through WhiteoutLib's loader, and
// each body's `physicsType` counted with its five values. Each id's most
// common values must be `Sc2PhysicsMaterials()`'s, bar the ids §2.1 marks:
// Dirt ships no body, Water's match nothing, and Lava's carry Rubber's. The
// counts are printed, so §2.1's table can be refreshed from the storage.
// WDX_MATERIAL_CENSUS_LIMIT caps the models read, WDX_MATERIAL_CENSUS_FILTER
// keeps paths containing it, and WDX_MATERIAL_CENSUS_SHARD (`i/n`) reads every
// n-th from the i-th.
// ============================================================================

#include "io/file_content_provider.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/wem/physics/materials.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

std::string Lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

/// A body's five values, rounded as the first census rounded them.
using Values = std::array<f32, 5>;

Values Rounded(const m3::RigidBody& body) {
    const auto round = [](f32 v, f32 step) { return std::round(v / step) * step; };
    return {round(body.density, 0.01f), round(body.friction, 0.001f), round(body.restitution, 0.001f),
            round(body.linearDamping, 0.001f), round(body.angularDamping, 0.001f)};
}

bool Same(const Values& a, const wem::PhysicsMaterialPreset& preset) {
    const Values b{preset.material.density, preset.material.friction, preset.material.restitution,
                   preset.linearDamping, preset.angularDamping};
    for (usize i = 0; i < a.size(); ++i)
        if (std::abs(a[i] - b[i]) > 1e-3f * std::max(1.0f, std::abs(b[i])))
            return false;
    return true;
}

} // namespace

TEST_CASE("StarCraft II's shipped bodies are made of the presets", "[.physics-material-census]") {
    const u32 limit = std::getenv("WDX_MATERIAL_CENSUS_LIMIT") ? std::atoi(std::getenv("WDX_MATERIAL_CENSUS_LIMIT")) : ~0u;
    const std::string filter =
        std::getenv("WDX_MATERIAL_CENSUS_FILTER") ? Lower(std::getenv("WDX_MATERIAL_CENSUS_FILTER")) : "";
    u32 shard = 0, shards = 1;
    if (const char* named = std::getenv("WDX_MATERIAL_CENSUS_SHARD"))
        std::sscanf(named, "%u/%u", &shard, &shards);
    shards = std::max(shards, 1u);

    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    REQUIRE(provider.HasCasc());
    for (const std::string& root : provider.OpenCascRoots())
        std::printf("[census] storage %s\n", root.c_str());
    std::vector<std::string> paths;
    u32 candidate = 0;
    for (const std::string& path : provider.ListFiles("", true)) {
        const std::string lower = Lower(path);
        if (lower.size() < 3 || lower.compare(lower.size() - 3, 3, ".m3") != 0 ||
            (!filter.empty() && lower.find(filter) == std::string::npos))
            continue;
        if (candidate++ % shards == shard && paths.size() < limit)
            paths.push_back(path);
    }
    std::printf("[census] %zu .m3 files\n", paths.size());

    std::map<u32, std::map<Values, u32>> byId;
    u32 files = 0, bodies = 0;
    for (const std::string& path : paths) {
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes || bytes->size() < 4)
            continue;
        m3::Parser parser;
        const m3::Model model = parser.parse(std::span<const u8>(bytes->data(), bytes->size()));
        ++files;
        for (const m3::RigidBody& body : model.rigidBodies) {
            ++byId[body.physicsType][Rounded(body)];
            ++bodies;
        }
    }
    std::printf("[census] %u files, %u bodies\n", files, bodies);
    REQUIRE(bodies > 0);

    const auto presets = wem::Sc2PhysicsMaterials();
    for (const auto& [id, counts] : byId) {
        u32 total = 0;
        const std::pair<const Values, u32>* top = nullptr;
        for (const auto& entry : counts) {
            total += entry.second;
            if (top == nullptr || entry.second > top->second)
                top = &entry;
        }
        std::printf("  id %2u  %6u bodies  most %6u: %.2f %.3f %.3f %.3f %.3f\n", id, total, top->second,
                    top->first[0], top->first[1], top->first[2], top->first[3], top->first[4]);
        // Past the table (the upgrade's 24), Dirt, Water and Lava: §2.1's marks.
        if (id >= presets.size() || id == 8 || id == 9 || id == 10)
            continue;
        CAPTURE(id);
        CHECK(Same(top->first, presets[id]));
    }
}

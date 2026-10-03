// ============================================================================
// C0's census (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §8): the parameters, particle
// counts and pins of StarCraft II's and Heroes' shipped cloths.
//
// Hidden, by hand, against the installs, as the body-material census is: every
// .m3 the StarCraft II product's storages list, read through WhiteoutLib's
// loader, and each PHCL that carries a cage clustered by its parameters
// (k-means on standardised values). Each cluster's medians are printed with
// the models it holds, which is what `Sc2ClothPresets()` was made from; the
// check is that every preset still sits at its cluster's middle.
// WDX_CLOTH_CENSUS_LIMIT caps the models read, WDX_CLOTH_CENSUS_FILTER keeps
// paths containing it, and WDX_CLOTH_CENSUS_SHARD (`i/n`) reads every n-th
// from the i-th.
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
#include <random>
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

constexpr usize kParams = 12;
constexpr std::array<const char*, kParams> kNames{"density", "tracking", "stretch", "horizontal", "bending", "damping",
                                                  "friction", "gravity", "shear",   "drag",       "lift",    "sphere"};
using Params = std::array<f32, kParams>;

Params Of(const m3::ClothPhysics& c) {
    return {c.density, c.tracking, c.stretchStiffness, c.horizontalStiffness, c.bendingStiffness, c.damping,
            c.friction, c.gravity, c.shearStiffness,   c.dragFactor,          c.liftFactor,       c.sphereStiffness};
}

Params Of(const wem::ClothPreset& p) {
    return {p.density,           p.sc2.tracking, p.stretchStiffness, p.sc2.horizontalStiffness,
            p.bendStiffness,     p.damping,      p.friction,         p.gravityScale,
            p.sc2.shearStiffness, p.sc2.dragFactor, p.sc2.liftFactor, p.sc2.sphereStiffness};
}

/// What a preset also sets but the clusters do not weigh.
constexpr usize kRest = 7;
constexpr std::array<const char*, kRest> kRestNames{"explosion", "wind",       "flatten", "skin collision",
                                                    "skin offset", "skin exponent", "skin stiffness"};
using Rest = std::array<f32, kRest>;

Rest RestOf(const m3::ClothPhysics& c) {
    return {c.explosionScale, c.windScale,     static_cast<f32>(c.flatten), static_cast<f32>(c.useSkinCollision),
            c.skinOffset,     c.skinExponent,  c.skinStiffness};
}

struct Sample {
    Params params{};
    Rest rest{};
    u32 particles = 0;
    u32 pinned = 0;
    std::string model;
};

f32 Median(std::vector<f32> values) {
    if (values.empty())
        return 0.0f;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

} // namespace

TEST_CASE("The shipped cloths cluster around the presets", "[.physics-cloth-census]") {
    const u32 limit = std::getenv("WDX_CLOTH_CENSUS_LIMIT") ? std::atoi(std::getenv("WDX_CLOTH_CENSUS_LIMIT")) : ~0u;
    const std::string filter =
        std::getenv("WDX_CLOTH_CENSUS_FILTER") ? Lower(std::getenv("WDX_CLOTH_CENSUS_FILTER")) : "";
    u32 shard = 0, shards = 1;
    if (const char* named = std::getenv("WDX_CLOTH_CENSUS_SHARD"))
        std::sscanf(named, "%u/%u", &shard, &shards);
    shards = std::max(shards, 1u);

    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    REQUIRE(provider.HasCasc());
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

    std::vector<Sample> samples;
    u32 records = 0;
    for (const std::string& path : paths) {
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes || bytes->size() < 4)
            continue;
        m3::Parser parser;
        const m3::Model model = parser.parse(std::span<const u8>(bytes->data(), bytes->size()));
        for (const m3::ClothPhysics& cloth : model.clothPhysics) {
            ++records;
            if (cloth.simEnabled.empty())
                continue; // a collider source
            Sample sample;
            sample.params = Of(cloth);
            sample.rest = RestOf(cloth);
            sample.particles = static_cast<u32>(cloth.simEnabled.size());
            for (const u8 flags : cloth.simEnabled)
                sample.pinned += (flags & 1u) == 0 ? 1u : 0u;
            const usize slash = path.find_last_of("/\\");
            sample.model = slash == std::string::npos ? path : path.substr(slash + 1);
            samples.push_back(std::move(sample));
        }
    }
    std::printf("[census] %u PHCL records, %zu with a cage\n", records, samples.size());
    REQUIRE(samples.size() >= 4);

    // Standardised, so a stiffness in [0, 1] and a gravity of 5 weigh alike.
    Params mean{}, spread{};
    for (const Sample& s : samples)
        for (usize i = 0; i < kParams; ++i)
            mean[i] += s.params[i] / static_cast<f32>(samples.size());
    for (const Sample& s : samples)
        for (usize i = 0; i < kParams; ++i)
            spread[i] += (s.params[i] - mean[i]) * (s.params[i] - mean[i]) / static_cast<f32>(samples.size());
    for (f32& v : spread)
        v = std::max(std::sqrt(v), 1e-4f);
    const auto scaled = [&](const Params& p) {
        Params out{};
        for (usize i = 0; i < kParams; ++i)
            out[i] = (p[i] - mean[i]) / spread[i];
        return out;
    };
    const auto distance = [](const Params& a, const Params& b) {
        f32 d = 0.0f;
        for (usize i = 0; i < kParams; ++i)
            d += (a[i] - b[i]) * (a[i] - b[i]);
        return d;
    };

    // k-means++, seeded, then Lloyd's.
    constexpr usize kClusters = 4;
    std::vector<Params> points;
    for (const Sample& s : samples)
        points.push_back(scaled(s.params));
    std::mt19937 random(1);
    std::vector<Params> centres{points[random() % points.size()]};
    while (centres.size() < kClusters) {
        std::vector<f32> weight;
        for (const Params& p : points) {
            f32 nearest = 1e30f;
            for (const Params& c : centres)
                nearest = std::min(nearest, distance(p, c));
            weight.push_back(nearest);
        }
        std::discrete_distribution<usize> pick(weight.begin(), weight.end());
        centres.push_back(points[pick(random)]);
    }
    std::vector<usize> member(points.size(), 0);
    for (int iteration = 0; iteration < 100; ++iteration) {
        for (usize p = 0; p < points.size(); ++p) {
            usize best = 0;
            for (usize c = 1; c < kClusters; ++c)
                if (distance(points[p], centres[c]) < distance(points[p], centres[best]))
                    best = c;
            member[p] = best;
        }
        for (usize c = 0; c < kClusters; ++c) {
            Params sum{};
            u32 count = 0;
            for (usize p = 0; p < points.size(); ++p) {
                if (member[p] != c)
                    continue;
                for (usize i = 0; i < kParams; ++i)
                    sum[i] += points[p][i];
                ++count;
            }
            if (count != 0)
                for (usize i = 0; i < kParams; ++i)
                    centres[c][i] = sum[i] / static_cast<f32>(count);
        }
    }

    std::vector<Params> medians;
    for (usize c = 0; c < kClusters; ++c) {
        std::vector<std::vector<f32>> values(kParams), rest(kRest);
        std::vector<f32> particles, pinned;
        std::map<std::string, u32> models;
        for (usize p = 0; p < samples.size(); ++p) {
            if (member[p] != c)
                continue;
            for (usize i = 0; i < kParams; ++i)
                values[i].push_back(samples[p].params[i]);
            for (usize i = 0; i < kRest; ++i)
                rest[i].push_back(samples[p].rest[i]);
            particles.push_back(static_cast<f32>(samples[p].particles));
            pinned.push_back(static_cast<f32>(samples[p].pinned) / std::max(1.0f, static_cast<f32>(samples[p].particles)));
            ++models[samples[p].model];
        }
        Params median{};
        for (usize i = 0; i < kParams; ++i)
            median[i] = Median(values[i]);
        medians.push_back(median);
        std::printf("[census] cluster %zu: %zu cloths, particles median %.0f (min %.0f max %.0f), pinned %.0f%%\n", c,
                    values[0].size(), Median(particles),
                    particles.empty() ? 0.0f : *std::min_element(particles.begin(), particles.end()),
                    particles.empty() ? 0.0f : *std::max_element(particles.begin(), particles.end()),
                    Median(pinned) * 100.0f);
        for (usize i = 0; i < kParams; ++i)
            std::printf("    %-10s %.3f\n", kNames[i], median[i]);
        for (usize i = 0; i < kRest && !rest[i].empty(); ++i)
            std::printf("    %-14s %.3f (min %.3f max %.3f)\n", kRestNames[i], Median(rest[i]),
                        *std::min_element(rest[i].begin(), rest[i].end()),
                        *std::max_element(rest[i].begin(), rest[i].end()));
        u32 shown = 0;
        for (const auto& [name, count] : models)
            if (shown++ < 24)
                std::printf("    %s x%u\n", name.c_str(), count);
    }

    // Each preset sits nearest the cluster it was named from.
    for (const wem::ClothPreset& preset : wem::Sc2ClothPresets()) {
        const Params at = scaled(Of(preset));
        f32 best = 1e30f;
        for (const Params& median : medians)
            best = std::min(best, distance(at, scaled(median)));
        CAPTURE(preset.name, best);
        CHECK(best < 1.0f);
    }
}

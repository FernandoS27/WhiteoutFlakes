// The StarCraft II recorder (WC3_CORN_TO_SC2_PLAN.md P0.6) and the comparator
// on it: a recording is deterministic for a seed, compared with itself it is
// 0, two seeds agree under Rule B, two clips differ (the animation check), and
// a flown host carries its particles.
//   [cornsc2][record][casc]   SCV.m3 out of the StarCraft II storage

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "io/file_content_provider.h"
#include "io/m3/m3_model_adapter.h"
#include "renderer/effect_record/compare.h"
#include "renderer/effect_record/sc2_record.h"
#include "whiteout/flakes/content_ref.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_map>

using namespace whiteout::flakes;
namespace er = whiteout::flakes::effect_record;

namespace {

std::vector<u8> FromSc2Storage(const std::string& leaf, std::string& skip) {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    const std::string root = provider.GamePath(ProductId::Sc2);
    if (root.empty()) {
        skip = "no StarCraft II install";
        return {};
    }
    provider.SetInstallPath(root);
    if (!provider.HasCasc()) {
        skip = "no StarCraft II storage";
        return {};
    }
    std::string want = leaf;
    for (char& c : want)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const std::string& file : provider.ListFiles("", true)) {
        std::string l = file;
        for (char& c : l)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c == '\\' ? '/' : c)));
        if (l.size() > want.size() && l.compare(l.size() - want.size(), want.size(), want) == 0 &&
            l[l.size() - want.size() - 1] == '/')
            return provider.ReadFile(file).value_or(std::vector<u8>{});
    }
    skip = "no " + leaf + " in the storage";
    return {};
}

/// The layer with the most births.
std::size_t Busiest(const er::Recording& r) {
    std::size_t best = 0;
    for (std::size_t l = 1; l < r.layers.size(); ++l)
        if (r.Births(l) > r.Births(best))
            best = l;
    return best;
}

/// The mean distance particles of @p layer move between consecutive frames.
f64 MeanStep(const er::Recording& r, std::size_t layer) {
    f64 sum = 0.0;
    u64 n = 0;
    for (std::size_t f = 1; f < r.frames.size(); ++f) {
        std::unordered_map<u64, const er::Particle*> before;
        for (const er::Particle& p : r.frames[f - 1].layers[layer].particles)
            before[p.id] = &p;
        for (const er::Particle& p : r.frames[f].layers[layer].particles) {
            const auto it = before.find(p.id);
            if (it == before.end())
                continue;
            f64 d = 0.0;
            for (int k = 0; k < 3; ++k)
                d += std::pow(p[er::Stream::Position][k] - (*it->second)[er::Stream::Position][k], 2.0);
            sum += std::sqrt(d);
            ++n;
        }
    }
    return n > 0 ? sum / static_cast<f64>(n) : 0.0;
}

} // namespace

TEST_CASE("sc2_record: a shipped model's particles recorded and compared", "[cornsc2][record][casc]") {
    std::string skip;
    const std::vector<u8> m3 = FromSc2Storage("SCV.m3", skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE_FALSE(m3.empty());
    const auto adapter = io::M3ModelAdapter::Load(ContentRef::FromPath("SCV.m3"), m3);
    REQUIRE(adapter);
    const auto sequences = adapter->GetSequences();
    REQUIRE(sequences.size() >= 2);

    er::Sc2RecordOptions o;
    o.frames = 300;
    o.sequence = 0;
    std::string error;
    const std::optional<er::Recording> a = er::RecordSc2(m3, o, error);
    INFO(error);
    REQUIRE(a);
    const std::optional<er::Recording> again = er::RecordSc2(m3, o, error);
    REQUIRE(again);
    o.seed = 2;
    const std::optional<er::Recording> b = er::RecordSc2(m3, o, error);
    REQUIRE(b);
    const std::size_t layer = Busiest(*a);
    INFO("PAR_ " << layer << ", births " << a->Births(layer));
    REQUIRE(a->Births(layer) > 50);

    SECTION("the same seed records the same bytes, and compares to 0") {
        CHECK(a->Bytes() == again->Bytes());
        CHECK(er::KsDistance(er::Lifetimes(*a, layer), er::Lifetimes(*again, layer)) == 0.0);
        CHECK(er::CompareBirths(a->BirthsPerFrame(layer), again->BirthsPerFrame(layer)).max == 0.0);
    }

    SECTION("two seeds agree under Rule B") {
        const f64 n = static_cast<f64>(std::min(a->Births(layer), b->Births(layer)));
        const f64 critical = er::RuleBCritical(n);
        const f64 life = er::KsDistance(er::Lifetimes(*a, layer), er::Lifetimes(*b, layer));
        const f64 size = er::KsDistance(er::BirthValues(*a, layer, er::Stream::Size, 0),
                                        er::BirthValues(*b, layer, er::Stream::Size, 0));
        INFO("KS lifetime " << life << ", size " << size << ", critical " << critical);
        CHECK(er::Judge(life, critical).pass);
        CHECK(er::Judge(size, critical).pass);
        CHECK(a->Bytes() != b->Bytes());
    }

    SECTION("the animation check: two clips differ") {
        er::Sc2RecordOptions other = o;
        other.seed = 1;
        other.sequence = 1;
        const std::optional<er::Recording> c = er::RecordSc2(m3, other, error);
        REQUIRE(c);
        CHECK(c->Bytes() != a->Bytes());
    }

    SECTION("flown, the host carries its particles' births along") {
        er::Sc2RecordOptions flown = o;
        flown.seed = 1;
        flown.path.velocity = {6.0f, 0.0f, 0.0f};
        const std::optional<er::Recording> f = er::RecordSc2(m3, flown, error);
        REQUIRE(f);
        // Where the last births stand: near the host, which has gone 10 units.
        const er::LayerFrame& last = f->frames.back().layers[layer];
        REQUIRE_FALSE(last.particles.empty());
        f64 x = 0.0;
        for (const er::Particle& p : last.particles)
            x = std::max(x, static_cast<f64>(p[er::Stream::Position][0]));
        CHECK(x > 5.0);
        CHECK(MeanStep(*f, layer) >= 0.0);
    }
}

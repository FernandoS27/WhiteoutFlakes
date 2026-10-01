// WoW 12.1's WMO detail doodads (MDDL) against the client's own code. The
// goldens in tools/wmo_detail_oracle/golden were recorded by running retail's
// ParseMDDL, GenerateLocs, sort and FillWmoInstances under Unicorn on real
// roots; here WhiteoutLib regenerates them from the install.

#include "oracle_golden.h"

#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"

#include <whiteout/models/wow/wmo/wmo.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace wmo = ::whiteout::models::wow::wmo;
using namespace whiteout::flakes;

namespace {

std::string Fnv64(const std::vector<u8>& bytes) {
    u64 h = 0xCBF29CE484222325ull;
    for (const u8 b : bytes)
        h = (h ^ b) * 0x100000001B3ull;
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(h));
    return text;
}

std::string Hex(const u8* bytes, std::size_t n) {
    std::string out;
    char pair[3];
    for (std::size_t i = 0; i < n; ++i) {
        std::snprintf(pair, sizeof(pair), "%02x", bytes[i]);
        out += pair;
    }
    return out;
}

wmo::DetailDoodadModel ModelOf(const wdx_golden::Value& p) {
    return {(p["flags"].U() & 1u) != 0, p["amount"].F(), p["minScale"].F(),
            p["maxScale"].F(),          p["yawMin"].F(), p["yawMax"].F()};
}

// Each run of equal id is one of 12.1's batches; a triangle past MOVI stops
// it, leaving the later slots unwritten.
std::vector<u8> Instances(const wmo::Group& group, u32 index,
                          const std::vector<wmo::DetailDoodadLoc>& locs,
                          const wmo::DetailDoodadModel& model) {
    const auto* set0 = group.colorSet0();
    const std::span<const wmo::Color> colors =
        set0 ? std::span<const wmo::Color>(*set0) : std::span<const wmo::Color>();
    std::vector<u8> out;
    for (std::size_t start = 0; start < locs.size();) {
        std::size_t end = start;
        while (end < locs.size() && locs[end].id == locs[start].id)
            ++end;
        bool stopped = false;
        for (std::size_t i = start; i < end; ++i) {
            wmo::DetailDoodadInstance instance{};
            if (!stopped) {
                const auto got = wmo::detailDoodadInstance(group, index, colors, locs[i], model);
                stopped = !got;
                if (got)
                    instance = *got;
            }
            const auto* p = reinterpret_cast<const u8*>(&instance);
            out.insert(out.end(), p, p + sizeof(instance));
        }
        start = end;
    }
    return out;
}

} // namespace

TEST_CASE("the detail doodads place and fill as 12.1's code does", "[wow][wmo][mddl][install]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    const auto golden = wdx_golden::Load(WDX_WMO_DETAIL_GOLDEN);
    io::ContentProviderCascFs fs(&provider);
    const wdx_golden::Value& params = (*golden)["params"];

    for (const auto& subject : (*golden)["subjects"].A()) {
        const u32 fdid = (*subject)["root"].U();
        wmo::Parser parser;
        const std::vector<u8> rootBytes = fs.readFile(fdid);
        const auto root = parser.parseRoot(rootBytes);
        REQUIRE(root);
        const auto data = wmo::parseDetailDoodads(*root);
        REQUIRE(data);
        for (const auto& record : (*subject)["groups"].A()) {
            const u32 index = (*record)["group"].U();
            INFO("root " << fdid << " group " << index);
            const std::vector<u8> groupBytes = fs.readFile(root->groupFileId(index, 0));
            const auto group = parser.parseGroup(groupBytes);
            REQUIRE(group);

            const auto locs = wmo::detailDoodadLocs(*root, *data, *group, index);
            std::vector<u8> packed;
            for (const auto& l : locs) {
                u8 rec[12];
                std::memcpy(rec, &l.triangle, 4);
                std::memcpy(rec + 4, &l.u, 2);
                std::memcpy(rec + 6, &l.v, 2);
                std::memcpy(rec + 8, &l.id, 4);
                packed.insert(packed.end(), rec, rec + 12);
            }
            const auto& head = (*record)["head"];
            for (std::size_t i = 0; i < head.Size() && i < locs.size(); ++i) {
                INFO("location " << i);
                CHECK(locs[i].triangle == head[i][0].U());
                CHECK(locs[i].u == head[i][1].U());
                CHECK(locs[i].v == head[i][2].U());
                CHECK(locs[i].id == head[i][3].U());
            }
            CHECK(locs.size() == (*record)["count"].U());
            CHECK(Fnv64(packed) == (*record)["hash"].S());

            const auto& unaligned = (*record)["instances"]["unaligned"];
            const std::vector<u8> plain =
                Instances(*group, index, locs, ModelOf(params["unaligned"]));
            CHECK(plain.size() / 32 == unaligned["count"].U());
            for (std::size_t i = 0; i < unaligned["head"].Size() && 32 * i < plain.size(); ++i)
                CHECK(Hex(plain.data() + 32 * i, 32) == unaligned["head"][i].S());
            CHECK(Fnv64(plain) == unaligned["hash"].S());

            // Aligned: the CRT's acosf/sinf/cosf put the rotation within one
            // step of ours; everything else is exact.
            const auto& aligned = (*record)["instances"]["aligned"];
            std::vector<u8> tilted = Instances(*group, index, locs, ModelOf(params["aligned"]));
            CHECK(tilted.size() / 32 == aligned["count"].U());
            const std::string& rotation = aligned["rotation"].S();
            u32 near = 0;
            for (std::size_t i = 0; 8 * i < rotation.size() && 32 * i < tilted.size(); ++i) {
                for (u32 k = 0; k < 4; ++k) {
                    const int theirs = std::stoi(rotation.substr(8 * i + 2 * k, 2), nullptr, 16);
                    const int ours = tilted[32 * i + 24 + k];
                    const int step = ((theirs - ours) % 256 + 256 + 128) % 256 - 128;
                    INFO("aligned " << i << " byte " << 24 + k);
                    CHECK(std::abs(step) <= 1);
                    near += step != 0 ? 1u : 0u;
                }
            }
            // A handful of ulp misses, never a drift across the board.
            CHECK(near <= 1u + rotation.size() / 8 / 50);
            for (std::size_t i = 0; 32 * i < tilted.size(); ++i)
                std::memset(tilted.data() + 32 * i + 24, 0, 4);
            CHECK(Fnv64(tilted) == aligned["hash"].S());
        }
    }
}

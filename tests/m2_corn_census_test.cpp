// G5 (M2_CORN_EMITTER_DESIGN.md §11): the World of Warcraft corpus as a census
// of what the CORN crossing meets, with the counts pinned so a new corpus or a
// change to the crossing that moves one says so.
//
// Every `.m2` under the corpus is parsed and imported into WEM as the export
// imports it, and each `M2ParticleEmitter` is counted: which path the client
// takes for its cells, how many of its tracks animate and so need lanes, and
// whether the writer spells it or it stays a PRE2, and why. All 14,060 files
// read: the 56 that M2_PARTICLE_FEATURES.md lists as making the parser attempt
// multi-GB allocations no longer do (checked 2026-09-22; they hold 722 of the
// emitters). Tagged `[.corpus]`: about a minute of work, run by name, skipped
// without the corpus.
//
// `WDX_CORN_CENSUS_TSV=<file>` also writes one row per emitter, which is where
// G2's carriers are picked from.

#include <catch2/catch_test_macros.hpp>

#include "export/m2_corn_lanes.h"
#include "export/m2_corn_writer.h"

#include <whiteout/models/cross/m2_wc3_emitters.h>
#include <whiteout/models/m2/parser.h>
#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/utils/os_file_system.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace cross = ::whiteout::models::cross;
namespace wem = ::whiteout::models::wem;

using whiteout::f32;
using whiteout::u32;
using whiteout::u64;
using whiteout::flakes::M2CornLanePlan;
using whiteout::flakes::M2CornTrack;
using PF = ::whiteout::m2::ParticleFlag;

namespace {

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WOW_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/WoW");
}

/// The most animated tracks one emitter has; one more slot counts the rest.
constexpr std::size_t kAnimatedSlots = 8;

/// What one emitter contributes.
struct EmitterCensus {
    u32 node = 0;
    std::string name;
    u32 emitterType = 0;
    u32 flags = 0;
    bool simple = false;
    bool animatedHeadCells = false;
    bool spins = false;
    /// Empty when the writer spells it.
    std::string refusal;
    u32 animatedTracks = 0;
    bool clock = false;
    bool overflow = false;
    /// The rate's and `enabled`'s timelines: the global loop's clip, or ~0 for
    /// the sequences; absent when the track does not animate.
    bool rateAnimated = false;
    u32 rateClip = ~0u;
    bool enabledAnimated = false;
    u32 enabledClip = ~0u;
    bool gravityAnimated = false;
    /// Lifetime tracks (colour, alpha, scale, cells) whose first key is not at
    /// 0, or whose last is not at 32767.
    u32 lifetimeOffEnds = 0;
    /// The client's pool, `(int)((rate + var) * 1.15 * (life + lifeVar))` at
    /// the rest values, leaves less than one slot over the steady population
    /// `rate * life`: the client then drops spawns that CORN makes.
    bool tightPool = false;
    /// The writer's ring holds the client's pool (`M2CornClientPool`, at the
    /// most the tracks reach), so the effect drops what the client drops.
    bool ringed = false;
    /// EXPT: an alpha cutoff above 0 somewhere in the life, and multipliers
    /// other than 1.
    bool cuts = false;
    bool constantCut = false;
    bool colorMult = false;
    bool alphaMult = false;
};

struct FileCensus {
    bool read = false;
    /// The record's emitters, before the import.
    u64 recordEmitters = 0;
    std::vector<EmitterCensus> emitters;
};

bool Animated(const std::vector<u32>& cells) {
    return std::adjacent_find(cells.begin(), cells.end(), std::not_equal_to<>()) != cells.end();
}

bool Has(u32 flags, PF f) {
    return (flags & static_cast<u32>(f)) != 0;
}

/// A lifetime track's key time as the record holds it (`KeyTime`, 0..32767).
long KeyTime(f32 t) {
    return std::lround(t * 32767.0f);
}

u32 LifetimeOffEnds(const wem::M2ParticleEmitterPayload& e) {
    u32 off = 0;
    for (const std::vector<f32>* times :
         {&e.colorTimes, &e.alphaTimes, &e.scaleTimes, &e.headCellTimes, &e.tailCellTimes}) {
        if (times->empty())
            continue;
        const bool first = KeyTime(times->front()) == 0;
        const bool last = times->size() < 2 || KeyTime(times->back()) == 32767;
        off += (first && last) ? 0 : 1;
    }
    return off;
}

FileCensus CensusOf(const fs::path& file) {
    FileCensus census;
    whiteout::utils::OsFileSystem vfs(file.parent_path().string());
    whiteout::m2::Parser parser;
    const whiteout::m2::Model model = parser.parse(vfs, file.string());
    census.recordEmitters = model.particleEmitters.size();
    const wem::M2Converter converter;
    wem::Result<wem::Document> converted = converter.fromM2(model);
    if (!converted.ok())
        return census;
    census.read = true;
    const wem::Document document = converted.take();
    for (u32 m = 0; m < document.models.size(); ++m) {
        const auto& nodes = document.models[m].nodes.nodes;
        for (u32 n = 0; n < nodes.size(); ++n) {
            if (nodes[n].kind != wem::NodeKind::M2ParticleEmitter)
                continue;
            const auto& e = std::get<wem::M2ParticleEmitterPayload>(nodes[n].payload);
            EmitterCensus out;
            out.node = n;
            out.name = nodes[n].name;
            out.emitterType = e.emitterType;
            out.flags = e.flags;
            out.simple = cross::M2IsSimple(e);
            out.animatedHeadCells = Animated(e.headCells);
            out.spins = e.spin != 0.0f || e.spinVariation != 0.0f;
            out.lifetimeOffEnds = LifetimeOffEnds(e);
            if (e.emissionRate > 0.0f && e.lifespan > 0.0f) {
                const f32 pool = std::floor((e.emissionRate + std::fabs(e.emissionRateVariation)) * 1.15f *
                                            (e.lifespan + std::fabs(e.lifespanVariation)));
                out.tightPool = pool < e.emissionRate * e.lifespan + 1.0f;
            }

            const M2CornLanePlan lanes = whiteout::flakes::PlanM2CornLanes(document, m, n);
            for (const auto& track : lanes.tracks)
                out.animatedTracks += track.animated ? 1 : 0;
            out.clock = lanes.clock.used;
            out.overflow = lanes.overflow;
            const auto& rate = lanes.tracks[static_cast<std::size_t>(M2CornTrack::EmissionRate)];
            const auto& enabled = lanes.tracks[static_cast<std::size_t>(M2CornTrack::Enabled)];
            out.rateAnimated = rate.animated;
            out.rateClip = rate.globalClip;
            out.enabledAnimated = enabled.animated;
            out.enabledClip = enabled.globalClip;
            out.gravityAnimated = lanes.tracks[static_cast<std::size_t>(M2CornTrack::Gravity)].animated;
            out.ringed = whiteout::flakes::M2CornClientPool(document, m, n, lanes) <=
                         whiteout::flakes::kM2CornRingSlots;
            for (const f32 c : e.alphaCutoffs)
                out.cuts = out.cuts || c > 0.0f;
            out.constantCut = out.cuts && std::adjacent_find(e.alphaCutoffs.begin(), e.alphaCutoffs.end(),
                                                             std::not_equal_to<>()) == e.alphaCutoffs.end();
            out.colorMult = e.colorMult != 1.0f;
            out.alphaMult = e.alphaMult != 1.0f;

            out.refusal = whiteout::flakes::M2CornRefusal(e, /*bends=*/true);
            if (out.refusal.empty() && lanes.overflow)
                out.refusal = "more animated tracks than lanes";
            // Written since the corpus was last read, which is gone: counted apart,
            // so that every number below stays the one it was measured at.
            const bool draws = e.emitterType >= 1 && e.emitterType <= 3;
            if (draws && (e.flags & static_cast<u32>(PF::Refraction)) != 0)
                out.refusal = "written since: a distortion particle, once its bend map is baked";
            else if (draws && (e.flags & static_cast<u32>(PF::ProjectParticle)) != 0)
                out.refusal = "written since: a projected particle";
            census.emitters.push_back(std::move(out));
        }
    }
    return census;
}

struct Census {
    u64 files = 0;
    u64 unread = 0;
    u64 recordEmitters = 0;
    u64 emitters = 0;
    u64 simple = 0;
    u64 simpleAnimatedHead = 0;
    std::array<u64, kAnimatedSlots + 1> animatedTracks{};
    u64 clocks = 0;
    u64 overflows = 0;
    u64 lifetimeOffEnds = 0;
    u64 tightPools = 0;
    u64 tightPoolsWritten = 0;
    u64 ringed = 0;
    u64 tightUnringed = 0;
    u64 cuts = 0;
    u64 cutsWritten = 0;
    u64 constantCutsWritten = 0;
    u64 colorMultWritten = 0;
    u64 alphaMultWritten = 0;
    u64 written = 0;
    std::map<std::string, u64> refusals;
};

void WriteTsv(const fs::path& out, const std::vector<fs::path>& files, const fs::path& root,
              const std::vector<FileCensus>& slots) {
    std::ofstream tsv(out, std::ios::binary);
    // `local`: flag 0x10, which WhiteoutLib names `WorldSpace` and which means
    // the opposite: set, a particle stays in its emitter's frame (m2_model_adapter's
    // `cfg.modelSpace`, from `CreateParticle`); clear, it is stamped into the
    // world at birth.
    tsv << "file\tnode\tname\ttype\tflags\tlocal\tsimple\tanimHead\tspins\tanimated\tclock\t"
           "rate\trateClip\tenabled\tenabledClip\tgravity\trefusal\n";
    const auto clip = [](bool animated, u32 c) {
        return !animated ? std::string("-") : c == ~0u ? std::string("seq") : std::to_string(c);
    };
    for (std::size_t k = 0; k < files.size(); ++k) {
        const std::string file = fs::relative(files[k], root).generic_string();
        for (const EmitterCensus& e : slots[k].emitters) {
            char flags[16];
            std::snprintf(flags, sizeof(flags), "0x%08X", e.flags);
            tsv << file << '\t' << e.node << '\t' << e.name << '\t' << e.emitterType << '\t' << flags
                << '\t' << (Has(e.flags, PF::WorldSpace) ? 1 : 0) << '\t' << e.simple << '\t'
                << e.animatedHeadCells << '\t' << e.spins << '\t' << e.animatedTracks << '\t'
                << e.clock << '\t' << e.rateAnimated << '\t' << clip(e.rateAnimated, e.rateClip)
                << '\t' << e.enabledAnimated << '\t' << clip(e.enabledAnimated, e.enabledClip)
                << '\t' << e.gravityAnimated << '\t' << (e.refusal.empty() ? "-" : e.refusal)
                << '\n';
        }
    }
}

/// The whole corpus, once per run: every file on its own slot, a worker per
/// hardware thread, merged after.
const Census* CorpusCensus() {
    static const Census* cached = [] () -> const Census* {
        std::error_code ec;
        const fs::path root = CorpusRoot();
        if (!fs::is_directory(root, ec))
            return nullptr;
        std::vector<fs::path> files;
        for (fs::recursive_directory_iterator it(root, ec), end; it != end; it.increment(ec)) {
            if (ec)
                break;
            if (!it->is_regular_file(ec))
                continue;
            std::string ext = it->path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext == ".m2")
                files.push_back(it->path());
        }
        std::sort(files.begin(), files.end());
        if (files.empty())
            return nullptr;

        std::vector<FileCensus> slots(files.size());
        const u32 workers = std::max(1u, std::thread::hardware_concurrency());
        std::vector<std::thread> threads;
        for (u32 w = 0; w < workers; ++w) {
            threads.emplace_back([&, w] {
                for (std::size_t k = w; k < files.size(); k += workers)
                    slots[k] = CensusOf(files[k]);
            });
        }
        for (std::thread& t : threads)
            t.join();

        auto* census = new Census();
        census->files = files.size();
        for (std::size_t k = 0; k < slots.size(); ++k) {
            const FileCensus& f = slots[k];
            census->recordEmitters += f.recordEmitters;
            if (!f.read) {
                ++census->unread;
                continue;
            }
            if (f.emitters.size() != f.recordEmitters)
                std::printf("  %s: %llu record emitters, %zu imported\n",
                            files[k].generic_string().c_str(),
                            static_cast<unsigned long long>(f.recordEmitters), f.emitters.size());
            for (const EmitterCensus& e : f.emitters) {
                ++census->emitters;
                census->simple += e.simple ? 1 : 0;
                census->simpleAnimatedHead += (e.simple && e.animatedHeadCells) ? 1 : 0;
                ++census->animatedTracks[std::min<std::size_t>(e.animatedTracks, kAnimatedSlots)];
                census->clocks += e.clock ? 1 : 0;
                census->overflows += e.overflow ? 1 : 0;
                census->lifetimeOffEnds += e.lifetimeOffEnds;
                census->tightPools += e.tightPool ? 1 : 0;
                census->tightPoolsWritten += (e.tightPool && e.refusal.empty()) ? 1 : 0;
                census->ringed += (e.ringed && e.refusal.empty()) ? 1 : 0;
                census->tightUnringed += (e.tightPool && !e.ringed && e.refusal.empty()) ? 1 : 0;
                census->cuts += e.cuts ? 1 : 0;
                census->cutsWritten += (e.cuts && e.refusal.empty()) ? 1 : 0;
                census->constantCutsWritten += (e.constantCut && e.refusal.empty()) ? 1 : 0;
                census->colorMultWritten += (e.colorMult && e.refusal.empty()) ? 1 : 0;
                census->alphaMultWritten += (e.alphaMult && e.refusal.empty()) ? 1 : 0;
                if (e.refusal.empty())
                    ++census->written;
                else
                    ++census->refusals[e.refusal];
            }
        }
        std::printf("m2 corn census: %llu files (%llu unread), %llu record emitters, %llu "
                    "imported, %llu simple, %llu simple with animated head cells\n",
                    static_cast<unsigned long long>(census->files),
                    static_cast<unsigned long long>(census->unread),
                    static_cast<unsigned long long>(census->recordEmitters),
                    static_cast<unsigned long long>(census->emitters),
                    static_cast<unsigned long long>(census->simple),
                    static_cast<unsigned long long>(census->simpleAnimatedHead));
        std::printf("  animated tracks per emitter:");
        for (std::size_t a = 0; a <= kAnimatedSlots; ++a)
            std::printf(" %zu:%llu", a, static_cast<unsigned long long>(census->animatedTracks[a]));
        std::printf("\n  clocks %llu, overflows %llu, lifetime tracks off 0..32767: %llu\n",
                    static_cast<unsigned long long>(census->clocks),
                    static_cast<unsigned long long>(census->overflows),
                    static_cast<unsigned long long>(census->lifetimeOffEnds));
        std::printf("  tight client pools %llu (%llu of them written); written with a ring %llu, "
                    "tight but too large for one %llu\n",
                    static_cast<unsigned long long>(census->tightPools),
                    static_cast<unsigned long long>(census->tightPoolsWritten),
                    static_cast<unsigned long long>(census->ringed),
                    static_cast<unsigned long long>(census->tightUnringed));
        std::printf("  EXPT: alpha cutoff above 0 on %llu (%llu written, %llu of those constant); "
                    "colorMult != 1 on %llu written, alphaMult != 1 on %llu written\n",
                    static_cast<unsigned long long>(census->cuts),
                    static_cast<unsigned long long>(census->cutsWritten),
                    static_cast<unsigned long long>(census->constantCutsWritten),
                    static_cast<unsigned long long>(census->colorMultWritten),
                    static_cast<unsigned long long>(census->alphaMultWritten));
        std::printf("  written %llu; refused:\n", static_cast<unsigned long long>(census->written));
        for (const auto& [reason, count] : census->refusals)
            std::printf("    %6llu  %s\n", static_cast<unsigned long long>(count), reason.c_str());

        if (const char* tsv = std::getenv("WDX_CORN_CENSUS_TSV"); tsv && *tsv)
            WriteTsv(fs::path(tsv), files, root, slots);
        return census;
    }();
    return cached;
}

} // namespace

TEST_CASE("the corpus's emitters take the client's simple path as counted", "[.corpus][m2][corn]") {
    const Census* census = CorpusCensus();
    if (census == nullptr)
        SKIP("no .m2 files under " + CorpusRoot().string());
    CHECK(census->files == 14060u);
    CHECK(census->unread == 0u);
    CHECK(census->recordEmitters == 52162u);
    CHECK(census->emitters == 52162u);
    // DetermineIfSimple (0x141967180) over every emitter, and of those the ones
    // whose head cells move: the emitters P0.5's reader changed.
    CHECK(census->simple == 10708u);
    CHECK(census->simpleAnimatedHead == 1215u);
    // The lifetime tracks' keys span the life, first to last: what
    // `CfxLifetimeKeys` relies on.
    CHECK(census->lifetimeOffEnds == 0u);
}

TEST_CASE("the corpus's emitters fit the lanes as counted", "[.corpus][m2][corn]") {
    const Census* census = CorpusCensus();
    if (census == nullptr)
        SKIP("no .m2 files under " + CorpusRoot().string());
    // Tracks whose value changes over some sequence or loop (`enabled`
    // included), per emitter. The design's census counted keyed tracks and got
    // 10,918 / 29,995 / 9,028 / 1,861 / 265 / 92 / 3; a keyed track that holds
    // one value is a constant here.
    const std::array<u64, kAnimatedSlots + 1> animated = {9521, 32120, 8917, 1166, 277, 139, 22, 0, 0};
    CHECK(census->animatedTracks == animated);
    // A clock where one timeline has more animated floats than lanes: all 14 are
    // compressed (vector) gravity with five more tracks, eight floats for seven
    // lanes. None runs out of lanes altogether.
    CHECK(census->clocks == 14u);
    CHECK(census->overflows == 0u);
}

TEST_CASE("the corpus's emitters the writer refuses, by reason", "[.corpus][m2][corn]") {
    const Census* census = CorpusCensus();
    if (census == nullptr)
        SKIP("no .m2 files under " + CorpusRoot().string());
    // A count moves only when a phase moves it. P1 (2026-09-22) wrote 15,281.
    // P2's emission and motion options (zSource 12, follow 688, inherited
    // velocity 174, squirt 528, twinkle 2,314, implosion 123) took 3,839
    // more; its drawing (tails 4,001, velocity-oriented heads 2,487, XY quads
    // 1,770, heads offset by spin 78) 8,336; and the spline emitters 170 of
    // their 196 — the rest are multi-texture (24) or projected (2), rows
    // that counted them under "spline" before. P3 takes the multi-texture
    // row; bone emitters stay PRE2. The multi-texture row is before the
    // export's bake, which flattens most of them to one texture when the
    // textures are written, as the distortion row is before its own.
    CHECK(census->written == 27626u);
    const std::map<std::string, u64> refusals = {
        {"a bone emitter", 9},
        {"a multi-texture particle the bake did not flatten (not written yet: P3)", 23061},
        {"written since: a projected particle", 1014},
        {"written since: a distortion particle, once its bend map is baked", 452},
    };
    CHECK(census->refusals == refusals);
    // The client's pool leaves under one slot over the steady population, so
    // it drops spawns (G2's netherdrake), at the rest values: 4,797, 3,490 of
    // them written. The writer's ring holds every pool of up to 8 slots —
    // 5,662 written emitters, tight or not — and drops what the client drops;
    // 248 tight pools are larger, and those effects spawn what the client
    // would drop.
    CHECK(census->tightPools == 4797u);
    CHECK(census->tightPoolsWritten == 3490u);
    CHECK(census->ringed == 5662u);
    CHECK(census->tightUnringed == 248u);
    // EXPT/EXP2 (P3): an alpha cutoff above 0 on 6,011 emitters, most of them
    // multi-texture, which the bake cuts frame by frame. Of the written
    // (single-texture) ones 497 cut, which neither our renderer's plain particle
    // shader nor the CORN effect does. colorMult reaches the multi-texture
    // shader alone, so the 13 written ones draw right; alphaMult is never drawn.
    CHECK(census->cuts == 6011u);
    CHECK(census->cutsWritten == 497u);
    CHECK(census->constantCutsWritten == 3u);
    CHECK(census->colorMultWritten == 13u);
    CHECK(census->alphaMultWritten == 65u);
}

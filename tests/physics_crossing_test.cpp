// G-X (WEM_PHYSICS_DESIGN.md §11): World of Warcraft and Diablo III physics
// crossed to StarCraft II through the viewer's own `.m3` export, then run by
// the StarCraft II runtime. The written file has to pass the client's chunk
// table, and what the runtime does with it has to be sane: bodies that move, a
// Diablo III death rig switched on in a Death clip, no NaN over 600 frames.

#include <catch2/catch_test_macros.hpp>

#include "export/m3_export.h"
#include "io/d3/d3_model_adapter.h"
#include "io/d3/d3_sno_cache.h"
#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"
#include "io/m3/m3_model_adapter.h"

#include "m3_client_chunk_table.h"

#include <whiteout/models/m3/parser.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::io;
namespace fs = std::filesystem;

namespace {

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus");
}

std::size_t SweepLimit() {
    if (const char* v = std::getenv("WDX_TEST_WEM_LIMIT"); v && *v)
        return static_cast<std::size_t>(std::strtoul(v, nullptr, 10));
    return 20;
}

std::vector<u8> ReadAll(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

struct TempDir {
    fs::path path;
    TempDir() : path(fs::temp_directory_path() / "physics_crossing_test") {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

/// Whether @p path carries physics: an inline PFDC, a PFID or a `.phys` beside it.
bool CarriesPhysics(const fs::path& path) {
    if (fs::exists(fs::path(path).replace_extension(".phys")))
        return true;
    const std::vector<u8> bytes = ReadAll(path);
    if (bytes.size() < 8 || std::memcmp(bytes.data(), "MD21", 4) != 0)
        return false;
    for (std::size_t pos = 0; pos + 8 <= bytes.size();) {
        if (std::memcmp(bytes.data() + pos, "PFDC", 4) == 0 || std::memcmp(bytes.data() + pos, "PFID", 4) == 0)
            return true;
        u32 size = 0;
        std::memcpy(&size, bytes.data() + pos + 4, 4);
        pos += 8 + static_cast<std::size_t>(size);
    }
    return false;
}

/// What the StarCraft II runtime did with a written file over @p frames of
/// @p sequence.
struct Run {
    bool stages = false;
    bool finite = true;
    bool wentDynamic = false;
    f32 moved = 0.0f; ///< How far physics took a bone from its animated place.
};

Run Simulate(renderer::model::IModelSource& source, std::size_t sequence, int frames) {
    Run run;
    renderer::animation::PoseStageList stages;
    source.CreatePoseStages(stages);
    std::erase_if(stages, [](const auto& stage) { return stage->NeedsHostInputs(); });
    run.stages = !stages.empty();
    const std::vector<i32> parents = source.GetSkeleton().nodeParents;
    const auto sequences = source.GetSequences();
    for (int frame = 0; frame < frames; ++frame) {
        ClipRef clip;
        PoseRequest request;
        if (sequence < sequences.size()) {
            const i32 length = sequences[sequence].endMs - sequences[sequence].startMs;
            clip.sequence = static_cast<i32>(sequence);
            clip.elapsedMs = length > 0 ? (std::min)(frame * 16, length) : 0;
            clip.timeMs = sequences[sequence].startMs + clip.elapsedMs;
            clip.weight = 1.0f;
            request.clips = std::span<const ClipRef>(&clip, 1);
        }
        renderer::model::FrameState fs = source.Evaluate(request);
        const std::vector<Matrix44f> animated = fs.boneWorldMatrices;
        renderer::animation::PoseStageContext ctx;
        ctx.nodeParents = parents;
        ctx.frameDtMs = 16;
        for (auto& stage : stages)
            stage->Run(fs, ctx);
        run.wentDynamic = run.wentDynamic || std::find(fs.physicsBodyDynamic.begin(), fs.physicsBodyDynamic.end(),
                                                       u8{1}) != fs.physicsBodyDynamic.end();
        for (std::size_t b = 0; b < fs.boneWorldMatrices.size(); ++b) {
            for (u32 r = 0; r < 4; ++r) {
                for (u32 c = 0; c < 4; ++c) {
                    const f32 v = fs.boneWorldMatrices[b].data[r][c];
                    run.finite = run.finite && std::isfinite(v);
                    if (b < animated.size())
                        run.moved = (std::max)(run.moved, std::abs(v - animated[b].data[r][c]));
                }
            }
        }
    }
    return run;
}

/// The loose Diablo III tree, by SNO id, with the groups physics reaches.
class D3CorpusProvider final : public IContentProvider {
public:
    bool Index() {
        const fs::path root = CorpusRoot() / "D3";
        std::error_code ec;
        if (!fs::is_directory(root, ec))
            return false;
        for (const char* group : {"Actor", "Appearances", "AnimSet", "Anim", "Physics", "Cloth"}) {
            for (fs::directory_iterator it(root / group, ec), end; it != end; it.increment(ec)) {
                if (ec)
                    break;
                std::ifstream stream(it->path(), std::ios::binary);
                char header[20];
                if (!stream.read(header, 20))
                    continue;
                i32 sno = 0;
                std::memcpy(&sno, header + 16, 4);
                paths_.emplace(sno, it->path());
                byGroup_[group].push_back(sno);
            }
            std::sort(byGroup_[group].begin(), byGroup_[group].end());
        }
        return !paths_.empty();
    }

    const std::vector<i32>& Group(const char* group) {
        return byGroup_[group];
    }

    RequestId Request(const ContentRef& ref, CompletionCallback done) override {
        RequestResult result;
        if (ref.IsFileId()) {
            if (auto it = paths_.find(static_cast<i32>(ref.fileId)); it != paths_.end()) {
                result.data = ReadAll(it->second);
                result.ok = !result.data.empty();
            }
        }
        done(std::move(result));
        return ++next_;
    }
    void Wait(RequestId) override {}
    void Cancel(RequestId) override {}
    void Pump() override {}

private:
    std::unordered_map<i32, fs::path> paths_;
    std::unordered_map<std::string, std::vector<i32>> byGroup_;
    RequestId next_ = 0;
};

bool IsDeathName(const std::string& name) {
    return name.size() >= 5 && std::equal(name.begin(), name.begin() + 5, "Death",
                                         [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) ==
                                                                     std::tolower(static_cast<unsigned char>(b)); }) &&
           (name.size() == 5 || name[5] == ' ');
}

/// The written `.m3`, checked against the client's own chunk table (G-V).
std::shared_ptr<M3ModelAdapter> LoadWritten(const fs::path& path, std::vector<std::string>& problems) {
    const std::vector<u8> bytes = ReadAll(path);
    const m3client::Report gv = m3client::Check(std::span<const u8>(bytes.data(), bytes.size()), true);
    problems.insert(problems.end(), gv.problems.begin(), gv.problems.end());
    return M3ModelAdapter::Load(ContentRef::FromPath(path.string()), std::span<const u8>(bytes.data(), bytes.size()));
}

} // namespace

TEST_CASE("G-X World of Warcraft physics crosses to StarCraft II", "[phys][crossing][corpus]") {
    const fs::path root = CorpusRoot() / "WoW";
    if (!fs::is_directory(root))
        SKIP("no WoW corpus under " + root.string());
    TempDir temp;
    FileContentProvider provider;
    provider.SetGame(ProductId::Wow);
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(root), end; it != end; ++it) {
        if (it->is_regular_file() && it->path().extension() == ".m2")
            files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    const std::size_t limit = SweepLimit();
    std::size_t crossed = 0, withBodies = 0, simulated = 0, moved = 0;
    for (const fs::path& path : files) {
        if (crossed >= limit)
            break;
        if (!CarriesPhysics(path))
            continue;
        INFO("model " << path.string());
        provider.SetBasePath(path.parent_path());
        const std::vector<u8> bytes = ReadAll(path);
        auto adapter = M2ModelAdapter::Load(ContentRef::FromPath(path.string()),
                                            std::span<const u8>(bytes.data(), bytes.size()), &provider);
        if (!adapter || adapter->GetMeshes().empty() || !adapter->SourceModel().physics.has_value())
            continue;
        M3ExportRequest request;
        request.subject = {adapter.get(), &provider, temp.path / (path.stem().string() + ".m3"), path.stem().string()};
        request.options.textures = false;
        const M3ExportReport report = ExportModelAsM3(request);
        INFO(report.error);
        REQUIRE(report.ok);
        ++crossed;
        std::vector<std::string> problems;
        auto written = LoadWritten(request.subject.outPath, problems);
        REQUIRE(written);
        for (const std::string& problem : problems)
            FAIL_CHECK("G-V " << problem);
        const bool bodies = !written->SourceModel().rigidBodies.empty();
        withBodies += bodies ? 1 : 0;
        const Run run = Simulate(*written, 0, 600);
        CHECK(run.finite);
        simulated += run.stages ? 1 : 0;
        // A dynamic body with no shape is kinematic in both games (bullmount).
        const auto& phys = *adapter->SourceModel().physics;
        const bool dynamic = std::any_of(phys.bodies.begin(), phys.bodies.end(), [](const auto& body) {
            return body.type != ::whiteout::m2::PhysicsBodyType::Kinematic && body.shapeCount > 0;
        });
        CHECK((run.stages || !dynamic));
        moved += run.moved > 1e-3f ? 1 : 0;
    }
    WARN("G-X WoW: " << crossed << " crossed, " << withBodies << " with bodies, " << simulated << " simulated, "
                     << moved << " moved a bone (cap " << limit << ")");
    if (crossed == 0)
        SKIP("no WoW physics model in the sample");
    CHECK(withBodies > 0);
    CHECK(moved > 0);
}

TEST_CASE("G-X Diablo III physics crosses to StarCraft II", "[phys][crossing][corpus]") {
    D3CorpusProvider provider;
    if (!provider.Index())
        SKIP("no Diablo III corpus under " + (CorpusRoot() / "D3").string());
    TempDir temp;
    D3SnoCache cache(&provider);
    const std::size_t limit = SweepLimit();
    std::size_t crossed = 0, withBodies = 0, deathDynamic = 0, withDeath = 0, cloths = 0, invisible = 0;
    for (const i32 actor : provider.Group("Actor")) {
        if (crossed >= limit)
            break;
        auto adapter = D3ModelAdapter::LoadActorBySno(actor, cache, /*lazyClips=*/true);
        if (!adapter || adapter->GetMeshes().empty())
            continue;
        const auto* app = &adapter->SourceAppearance();
        const bool collapse = std::any_of(app->arBones.begin(), app->arBones.end(), [](const auto& bone) {
            return std::any_of(bone.arCollisionShapes.begin(), bone.arCollisionShapes.end(),
                               [](const auto& s) { return s.nLodIndex == 1 && s.flScaleX > 0.0f; });
        });
        if (!collapse)
            continue;
        INFO("actor #" << actor);
        M3ExportRequest request;
        request.subject = {adapter.get(), &provider, temp.path / ("actor_" + std::to_string(actor) + ".m3"),
                           "actor_" + std::to_string(actor)};
        request.options.textures = false;
        const M3ExportReport report = ExportModelAsM3(request);
        INFO(report.error);
        REQUIRE(report.ok);
        ++crossed;
        std::vector<std::string> problems;
        auto written = LoadWritten(request.subject.outPath, problems);
        for (const std::string& problem : problems)
            FAIL_CHECK("G-V " << problem);
        if (!written) {
            // Nothing drawn under the look (CannibalInvisibleTrigger, Brickhouse's
            // death pieces): the file is physics alone, which the loader refuses.
            const std::vector<u8> geosetHidden = adapter->Evaluate(PoseRequest{}).geosetHidden;
            CHECK((!geosetHidden.empty() && std::all_of(geosetHidden.begin(), geosetHidden.end(),
                                                        [](u8 hidden) { return hidden != 0; })));
            const std::vector<u8> bytes = ReadAll(request.subject.outPath);
            const auto parsed = ::whiteout::m3::Parser().parse(std::span<const u8>(bytes.data(), bytes.size()));
            CHECK(parsed.vertices.vertexCount() == 0);
            withBodies += parsed.rigidBodies.empty() ? 0 : 1;
            ++invisible;
            continue;
        }
        const auto& m3 = written->SourceModel();
        withBodies += m3.rigidBodies.empty() ? 0 : 1;
        for (const auto& cloth : m3.clothPhysics)
            CHECK(cloth.simEnabled.size() <= 256u);
        cloths += m3.clothPhysics.size();
        const auto sequences = written->GetSequences();
        const auto death = std::find_if(sequences.begin(), sequences.end(),
                                        [](const auto& s) { return IsDeathName(s.name); });
        if (death == sequences.end())
            continue;
        ++withDeath;
        const Run run = Simulate(*written, static_cast<std::size_t>(death - sequences.begin()), 600);
        CHECK(run.finite);
        deathDynamic += run.wentDynamic ? 1 : 0;
    }
    WARN("G-X D3: " << crossed << " actors with a collapse crossed, " << withBodies << " with bodies, " << withDeath
                    << " with a Death clip, " << deathDynamic << " went dynamic in it, " << cloths
                    << " cloths, " << invisible << " drew nothing (cap " << limit << ")");
    if (crossed == 0)
        SKIP("no Diablo III actor with a collapse rig in the sample");
    CHECK(withBodies == crossed);
    CHECK(deathDynamic == withDeath);
}

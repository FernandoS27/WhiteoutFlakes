// G-X (WEM_PHYSICS_DESIGN.md §11): World of Warcraft and Diablo III physics
// crossed to StarCraft II through the viewer's own `.m3` export, then run by
// the StarCraft II runtime. The written file has to pass the client's chunk
// table, and what the runtime does with it has to be sane: bodies that move, a
// Diablo III death rig switched on in the Death clips whose animation collapses
// the actor and in no other, no NaN over 600 frames.

#include <catch2/catch_test_macros.hpp>

#include "export/m3_export.h"
#include "io/d3/d3_model_adapter.h"
#include "io/d3/d3_sno_cache.h"
#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"
#include "io/m3/m3_model_adapter.h"
#include "io/wem/wem_export.h"
#include "export/pose_stage_physics.h"

#include "m3_client_chunk_table.h"

#include <whiteout/models/cross/m2_wc3_sequences.h>
#include <whiteout/models/m3/parser.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/switches.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::io;
namespace fs = std::filesystem;
namespace wem = ::whiteout::models::wem;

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
    // The loose corpus, else a sample of the install's rigs read from CASC:
    // the loose one was deleted for the install (2026-09-29).
    const fs::path root = CorpusRoot() / "WoW";
    const bool loose = fs::is_directory(root);
    TempDir temp;
    FileContentProvider provider;
    provider.SetGame(ProductId::Wow);
    std::vector<fs::path> files;
    if (loose) {
        for (fs::recursive_directory_iterator it(root), end; it != end; ++it) {
            if (it->is_regular_file() && it->path().extension() == ".m2")
                files.push_back(it->path());
        }
        std::sort(files.begin(), files.end());
    } else {
        provider.SetListfilePath((CorpusRoot() / "community-listfile.csv").string());
        provider.SetTactKeyPath((CorpusRoot() / "tactkeys.txt").string());
        if (!provider.HasCasc())
            SKIP("no WoW corpus under " + root.string() + " and no World of Warcraft install");
        // Shared and private worlds, sprung shoulders, gravity scaled down,
        // up and below zero, and more scaled bodies than Local channels.
        for (const char* path : {"creature/wingederedar/wingederedar.m2", "spells/horde_arenaflagr1.m2",
                                 "creature/lorthemar/lorthemar.m2", "creature/zul/zul.m2",
                                 "creature/kelpelemental/kelpelemental.m2", "creature/titanracorrupted/titanracorrupted.m2",
                                 "creature/aqir/aqir.m2"})
            files.emplace_back(path);
    }
    const std::size_t limit = SweepLimit();
    std::size_t crossed = 0, withBodies = 0, simulated = 0, moved = 0;
    for (const fs::path& path : files) {
        if (crossed >= limit)
            break;
        if (loose && !CarriesPhysics(path))
            continue;
        INFO("model " << path.string());
        std::vector<u8> bytes;
        if (loose) {
            provider.SetBasePath(path.parent_path());
            bytes = ReadAll(path);
        } else if (const std::optional<std::vector<u8>> read = provider.ReadFile(path.generic_string())) {
            bytes = *read;
        }
        auto adapter = M2ModelAdapter::Load(ContentRef::FromPath(loose ? path.string() : path.generic_string()),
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
        // A body the game cannot scale the gravity of is pushed by a field.
        const auto& source = *adapter->SourceModel().physics;
        const bool scaled = std::any_of(source.bodies.begin(), source.bodies.end(), [](const auto& body) {
            return body.type == ::whiteout::m2::PhysicsBodyType::Dynamic && body.shapeCount > 0 && body.gravityScale != 1.0f;
        });
        CHECK(scaled == !written->SourceModel().forces.empty());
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
    // The loose corpus, else a stride through the install's actors read from
    // CASC: the loose one was deleted for the install (2026-09-29).
    D3CorpusProvider loose;
    FileContentProvider install;
    IContentProvider* provider = &loose;
    std::vector<i32> snos;
    std::vector<std::string> paths;
    if (loose.Index()) {
        snos = loose.Group("Actor");
    } else {
        install.SetGame(ProductId::D3);
        if (install.GamePath(ProductId::D3).empty() || !install.HasCasc())
            SKIP("no Diablo III corpus under " + (CorpusRoot() / "D3").string() + " and no Diablo III install");
        provider = &install;
        std::size_t candidate = 0;
        for (const std::string& path : install.ListFiles("", true))
            if (path.size() > 4 && path.compare(path.size() - 4, 4, ".acr") == 0 && candidate++ % 7 == 0)
                paths.push_back(path);
    }
    TempDir temp;
    D3SnoCache cache(provider);
    const std::size_t limit = SweepLimit();
    std::size_t crossed = 0, withBodies = 0, deathDynamic = 0, withDeath = 0, collapses = 0, cloths = 0, invisible = 0;
    for (std::size_t a = 0; a < std::max(snos.size(), paths.size()) && crossed < limit; ++a) {
        std::shared_ptr<D3ModelAdapter> adapter;
        std::string name;
        if (!snos.empty()) {
            adapter = D3ModelAdapter::LoadActorBySno(snos[a], cache, /*lazyClips=*/true);
            name = "actor_" + std::to_string(snos[a]);
        } else if (const std::optional<std::vector<u8>> bytes = install.ReadFile(paths[a])) {
            adapter = D3ModelAdapter::LoadActor(ContentRef::FromPath(paths[a]), *bytes, cache, /*lazyClips=*/true);
            name = fs::path(paths[a]).stem().string();
        }
        if (!adapter || adapter->GetMeshes().empty())
            continue;
        const auto* app = &adapter->SourceAppearance();
        const bool collapse = std::any_of(app->arBones.begin(), app->arBones.end(), [](const auto& bone) {
            return std::any_of(bone.arCollisionShapes.begin(), bone.arCollisionShapes.end(),
                               [](const auto& s) { return s.nLodIndex == 1 && s.flScaleX > 0.0f; });
        });
        if (!collapse)
            continue;
        INFO("actor " << name);
        // Which clips collapse the actor, under the names the export writes.
        WemExportResult source = ExportModelToWem(*adapter, provider, WemExportOptions{});
        REQUIRE(source.ok());
        wem::Diagnostics renames;
        RestateClipNamesForM3(*source.document, renames);
        std::map<std::string, bool> drops;
        for (const wem::Clip& clip : source.document->clips) {
            const wem::Model& model = source.document->models[clip.model];
            bool drop = false;
            for (const wem::PhysicsRig& rig : model.physics.rigs) {
                const wem::SubTrack* track =
                    wem::FindSubTrack(clip, wem::FindPhysicsChannel(model, rig.id, wem::Channel::PhysicsRagdoll));
                f32 value = 0.0f;
                if (track && track->values.size() >= sizeof value)
                    std::memcpy(&value, track->values.data(), sizeof value);
                drop = drop || value >= 0.5f;
            }
            drops[clip.name] = drops[clip.name] || drop;
        }
        M3ExportRequest request;
        request.subject = {adapter.get(), provider, temp.path / (name + ".m3"), name};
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
        // A Death clip goes dynamic where the actor's animation collapses it,
        // and only there: an animated death keeps its animation.
        const auto sequences = written->GetSequences();
        for (std::size_t s = 0; s < sequences.size(); ++s) {
            const std::string sequence = sequences[s].name.c_str();
            if (!IsDeathName(sequence))
                continue;
            INFO("clip " << sequence);
            ++withDeath;
            const bool drop = drops[sequence];
            collapses += drop ? 1 : 0;
            const Run run = Simulate(*written, s, 300);
            CHECK(run.finite);
            CHECK(run.wentDynamic == drop);
            deathDynamic += run.wentDynamic ? 1 : 0;
        }
    }
    WARN("G-X D3: " << crossed << " actors with a collapse crossed, " << withBodies << " with bodies, " << withDeath
                    << " Death clips, " << collapses << " collapse the actor, " << deathDynamic
                    << " went dynamic, " << cloths << " cloths, " << invisible << " drew nothing (cap " << limit
                    << ")");
    if (crossed == 0)
        SKIP("no Diablo III actor with a collapse rig in the sample");
    CHECK(withBodies == crossed);
    CHECK(collapses > 0);
}

// How near a World of Warcraft rig restated for StarCraft II moves to the rig
// itself, both run by the editor's host on the same clips: what the M3 export's
// restatement is chosen by. Hidden; WDX_FIDELITY_MODELS names `.m2` paths in the
// World of Warcraft install, `;` between them.
TEST_CASE("World of Warcraft physics restated for StarCraft II moves as it did", "[.wow-sc2-fidelity]") {
    namespace wem = ::whiteout::models::wem;
    const char* list = std::getenv("WDX_FIDELITY_MODELS");
    if (list == nullptr)
        SKIP("set WDX_FIDELITY_MODELS to .m2 paths in the World of Warcraft install");
    FileContentProvider provider;
    provider.SetGame(ProductId::Wow);
    provider.SetListfilePath("C:/Projects/WhiteoutLib/Corpus/community-listfile.csv");
    provider.SetTactKeyPath("C:/Projects/WhiteoutLib/Corpus/tactkeys.txt");
    REQUIRE(provider.HasCasc());
    std::vector<std::string> paths;
    for (std::string rest = list; !rest.empty();) {
        const std::size_t cut = rest.find(';');
        paths.push_back(rest.substr(0, cut));
        rest = cut == std::string::npos ? std::string() : rest.substr(cut + 1);
    }
    for (const std::string& path : paths) {
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes || bytes->empty()) {
            WARN("not in the install: " << path);
            continue;
        }
        auto adapter = M2ModelAdapter::Load(ContentRef::FromPath(path), std::span<const u8>(bytes->data(), bytes->size()),
                                            &provider);
        REQUIRE(adapter);
        io::WemExportResult exported = io::ExportModelToWem(*adapter, &provider, io::WemExportOptions{});
        REQUIRE(exported.ok());
        wem::Document original = std::move(*exported.document);
        ::whiteout::models::cross::CrossM2Looping(original);
        const wem::PhysicsSet& physics = original.models[0].physics;
        const bool privateWorld = !physics.rigs.empty() && physics.rigs.front().wow &&
                                  physics.rigs.front().wow->kind == wem::WowPhysicsKind::PrivateWorld;
        std::vector<u32> moving;
        for (const wem::PhysicsBody& body : physics.bodies)
            if (body.motion == wem::BodyMotion::Dynamic && !body.shapes.empty())
                moving.push_back(body.node);
        // The variants, each with what the export does to one part of it. A
        // shoulder's position motor springs its twist alone, toward rest, with
        // no ceiling (Snowball's `MotorMode::Spring`); StarCraft II has limits
        // and no spring. A twist let go, a joint welded in its place and a
        // twist held were measured: held came nearest (2026-10-18).
        const f32 gravity = wem::DefaultGravity(wem::GameOf(original.defaultProfile));
        const auto motorsOff = [](wem::Document& d) {
            for (wem::PhysicsJoint& joint : d.models[0].physics.joints)
                joint.motor = wem::JointMotorMode::Off;
        };
        const auto gravityOne = [](wem::Document& d) {
            for (wem::PhysicsBody& body : d.models[0].physics.bodies)
                body.gravityScale = 1.0f;
        };
        const auto fields = [&](wem::Document& d) {
            wem::Diagnostics ignored;
            wem::CarryGravityScale(d, wem::ProfileId::Sc2, gravity, ignored);
        };
        const auto held = [](wem::Document& d) {
            wem::Diagnostics ignored;
            wem::HoldSprungTwists(d, wem::ProfileId::Sc2, ignored);
        };
        struct Variant {
            const char* name;
            std::function<void(wem::Document&)> apply;
        };
        const std::vector<Variant> variants = {
            // What a nudge alone moves the figures by: the noise under the rest.
            {"the rig, nudged (the noise)",
             [](wem::Document& d) {
                 for (wem::PhysicsBody& body : d.models[0].physics.bodies)
                     for (wem::PhysicsShape& shape : body.shapes)
                         shape.material.density *= 1.0001f;
             }},
            {"motors off, gravity scale 1 (the export before)", [&](wem::Document& d) { motorsOff(d); gravityOne(d); }},
            {"motors off, gravity fields", [&](wem::Document& d) { motorsOff(d); fields(d); }},
            {"twists held, gravity fields (the export now)", [&](wem::Document& d) { held(d); motorsOff(d); fields(d); }},
        };
        u32 scaled = 0, sprung = 0;
        for (const wem::PhysicsBody& body : physics.bodies)
            scaled += body.motion == wem::BodyMotion::Dynamic && body.gravityScale != 1.0f ? 1u : 0u;
        for (const wem::PhysicsJoint& joint : physics.joints)
            sprung += joint.kind == wem::JointKind::ConeTwist && joint.motor == wem::JointMotorMode::Position ? 1u : 0u;
        std::printf("[fidelity] %s: %zu dynamic bodies, %u gravity-scaled, %u sprung shoulders%s\n", path.c_str(),
                    moving.size(), scaled, sprung, privateWorld ? " (PHYT 4)" : "");
        // A rig is chaotic: a nudge sends it elsewhere step by step, so it is
        // judged by how it moves, not where: how far the bones hang from their
        // animation, and how fast they swing.
        struct Motion {
            f64 hang = 0.0;  ///< Degrees from the animation, on average.
            f64 swing = 0.0; ///< Degrees a second, on average.
        };
        const auto motionOf = [&](const wem::BakeRun& run) {
            const wem::Animator animator(original, 0);
            Motion out;
            u64 count = 0;
            for (u32 i = 0; i <= run.steps; ++i) {
                wem::Mix mix;
                mix.plays.push_back(wem::Play{run.clip, static_cast<f32>(i) * run.dt, 1.0f, false});
                wem::Pose pose;
                animator.sample(mix, pose, true);
                for (std::size_t n = 0; n < run.nodes.size(); ++n) {
                    if (std::find(moving.begin(), moving.end(), run.nodes[n]) == moving.end() ||
                        run.nodes[n] >= pose.local.size())
                        continue;
                    const auto angle = [](const Quaternion& p, const Quaternion& q) {
                        const f32 dot = std::min(1.0f, std::abs(p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w));
                        return 2.0 * std::acos(dot) * 57.2957795;
                    };
                    const Quaternion& now = run.localsAt(run.first + i)[n].rotation;
                    out.hang += angle(now, pose.local[run.nodes[n]].rotation);
                    if (i > 0)
                        out.swing += angle(now, run.localsAt(run.first + i - 1)[n].rotation) / run.dt;
                    ++count;
                }
            }
            if (count != 0) {
                out.hang /= static_cast<f64>(count);
                out.swing /= static_cast<f64>(count);
            }
            return out;
        };
        for (const char* wanted : {"Stand", "Walk", "Run"}) {
            const u32 clip = wem::FindClipNamed(original, 0, wanted);
            if (clip == wem::kInvalidIndex)
                continue;
            flakes::StagePhysics host;
            const wem::BakeRun base = wem::SimulateClip(original, clip, host.BakeHooks());
            REQUIRE(base.complete);
            const Motion was = motionOf(base);
            std::printf("[fidelity]   %-6s %-44s hang %6.2f deg, swing %7.1f deg/s\n", wanted, "the rig itself", was.hang,
                        was.swing);
            for (const Variant& variant : variants) {
                wem::Document changed = original;
                variant.apply(changed);
                flakes::StagePhysics other;
                const wem::BakeRun run = wem::SimulateClip(changed, clip, other.BakeHooks());
                REQUIRE(run.complete);
                const Motion now = motionOf(run);
                std::printf("[fidelity]   %-6s %-44s hang %6.2f deg (%+5.0f%%), swing %7.1f deg/s (%+5.0f%%)\n", wanted,
                            variant.name, now.hang, was.hang > 0 ? 100.0 * (now.hang / was.hang - 1.0) : 0.0, now.swing,
                            was.swing > 0 ? 100.0 * (now.swing / was.swing - 1.0) : 0.0);
            }
        }
    }
}

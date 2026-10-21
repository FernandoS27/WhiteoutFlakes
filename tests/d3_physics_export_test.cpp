// ============================================================================
// Diablo III's physics exported, over the install (D3_PHYSICS_PLAN.md *Export
// bake*). Hidden, by hand:
//
//  - `[.d3-export-bake]`: each actor with a rig or a cloth converted as the
//    viewer converts it, and an export's bake (`wem::BakeForExport`) run on
//    it: which clips it bakes, which bodies it moves off the animation, and
//    how far it takes each cloth off its skin. With WDX_D3_PHYSICS_MDX set,
//    the whole export to Warcraft III too; with WDX_D3_PHYSICS_M3, the whole
//    export to StarCraft II, against the client's chunk table and the game
//    editor's rules, and run by the StarCraft II runtime.
//
//  - `[.d3-cloth-parity]`: the bake's cloth against the game's own solver on
//    the same clip, particle by particle (WDX_D3_PHYSICS_CLIPS clips an actor,
//    WDX_D3_CLOTH_TRY a tuning tried); `[.d3-cloth-rest]` that solver at rest.
//  - `[.d3-cloth-seed]`: a cloth block's particles against the mesh vertices
//    they name; `[.d3-ragdoll-events]`: where the collapse is fired from.
//  - `[.d3-export-time]`: the viewer's `.mdx` export, timed stage by stage.
//  - `[.d3-cloth-restate]`: a baked cloth drawn after the rig is restated for
//    Warcraft III, and through its made bones at Medium and Full detail.
//
// WDX_TEST_D3_INSTALL names the install where it is not found; WDX_D3_PHYSICS_
// LIMIT caps the actors read, _FILTER keeps paths containing it, _SHARD (`i/n`)
// reads every n-th from the i-th, _SHOW prints each actor's clips, _TRACE the
// first cloth's travel, _ALL takes actors without physics too.
// ============================================================================

#include "export/m3_export.h"
#include "export/mdx_export.h"
#include "export/pose_stage_physics.h"
#include "io/d3/d3_model_adapter.h"
#include "io/d3/d3_sno_cache.h"
#include "io/file_content_provider.h"
#include "io/m3/m3_model_adapter.h"
#include "io/wem/wem_export.h"
#include "renderer/profiles/diablo3/d3_cloth.h"

#include "m3_client_chunk_table.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/d3_converter.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/cloth_bake.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/switches.h>
#include <whiteout/models/wem/retarget.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

std::string Lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/// The install's actors.
struct Storage {
    io::FileContentProvider provider;
    std::vector<std::string> actors;

    bool Open() {
        if (const std::string root = Env("WDX_TEST_D3_INSTALL"); !root.empty())
            provider.SetInstallPath(root);
        provider.SetGame(ProductId::D3);
        if (provider.GamePath(ProductId::D3).empty() || !provider.HasCasc())
            return false;
        const u32 limit = Env("WDX_D3_PHYSICS_LIMIT").empty() ? ~0u : std::atoi(Env("WDX_D3_PHYSICS_LIMIT").c_str());
        const std::string filter = Lower(Env("WDX_D3_PHYSICS_FILTER"));
        u32 shard = 0, shards = 1;
        if (const std::string named = Env("WDX_D3_PHYSICS_SHARD"); !named.empty())
            std::sscanf(named.c_str(), "%u/%u", &shard, &shards);
        shards = std::max(shards, 1u);
        u32 candidate = 0;
        for (const std::string& path : provider.ListFiles("", true)) {
            const std::string lower = Lower(path);
            if (lower.size() < 4 || lower.compare(lower.size() - 4, 4, ".acr") != 0 ||
                (!filter.empty() && lower.find(filter) == std::string::npos))
                continue;
            if (candidate++ % shards == shard && actors.size() < limit)
                actors.push_back(path);
        }
        return true;
    }
};

std::vector<u8> ReadAll(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return file ? std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>())
                : std::vector<u8>{};
}

Vector3f Origin(const Matrix44f& m) {
    return {m.data[3][0], m.data[3][1], m.data[3][2]};
}

const char* StartName(wem::RigStart start) {
    switch (start) {
    case wem::RigStart::Always:
        return "always";
    case wem::RigStart::OnDeath:
        return "on death";
    case wem::RigStart::Never:
        return "never";
    default:
        return "other";
    }
}

/// What the StarCraft II runtime made of a written `.m3` in one clip.
struct Run {
    bool finite = true;
    bool wentDynamic = false;
};

Run Simulate(renderer::model::IModelSource& source, std::size_t sequence, int frames) {
    Run run;
    renderer::animation::PoseStageList stages;
    source.CreatePoseStages(stages);
    std::erase_if(stages, [](const auto& stage) { return stage->NeedsHostInputs(); });
    const std::vector<i32> parents = source.GetSkeleton().nodeParents;
    const auto sequences = source.GetSequences();
    for (int frame = 0; frame < frames; ++frame) {
        ClipRef clip;
        PoseRequest request;
        if (sequence < sequences.size()) {
            const i32 length = sequences[sequence].endMs - sequences[sequence].startMs;
            clip.sequence = static_cast<i32>(sequence);
            clip.elapsedMs = length > 0 ? std::min(frame * 16, length) : 0;
            clip.timeMs = sequences[sequence].startMs + clip.elapsedMs;
            clip.weight = 1.0f;
            request.clips = std::span<const ClipRef>(&clip, 1);
        }
        renderer::model::FrameState fs = source.Evaluate(request);
        renderer::animation::PoseStageContext ctx;
        ctx.nodeParents = parents;
        ctx.frameDtMs = 16;
        for (auto& stage : stages)
            stage->Run(fs, ctx);
        run.wentDynamic = run.wentDynamic || std::find(fs.physicsBodyDynamic.begin(), fs.physicsBodyDynamic.end(),
                                                       u8{1}) != fs.physicsBodyDynamic.end();
        for (const Matrix44f& m : fs.boneWorldMatrices)
            for (u32 r = 0; r < 4; ++r)
                for (u32 c = 0; c < 4; ++c)
                    run.finite = run.finite && std::isfinite(m.data[r][c]);
    }
    return run;
}

} // namespace

TEST_CASE("an export bakes a Diablo III actor's physics, and restates it for StarCraft II", "[.d3-export-bake]") {
    Storage storage;
    REQUIRE(storage.Open());
    io::D3SnoCache cache(&storage.provider);
    const bool showClips = !Env("WDX_D3_PHYSICS_SHOW").empty();
    const bool mdxArm = !Env("WDX_D3_PHYSICS_MDX").empty();
    const bool m3Arm = !Env("WDX_D3_PHYSICS_M3").empty();
    const fs::path temp = fs::temp_directory_path() / "d3_physics_export_test";
    if (m3Arm) {
        fs::remove_all(temp);
        fs::create_directories(temp);
    }

    u32 read = 0, figures = 0, always = 0, onDeath = 0, clips = 0, inSet = 0, bakedClips = 0, deathClips = 0;
    u32 cloths = 0, clothsKeyed = 0, bodiesMoved = 0, bodies = 0, notFinite = 0;
    u32 mdxFailed = 0, mdxErrors = 0, mdxIdle = 0, m3Failed = 0, m3Problems = 0, m3Checks = 0, m3Bodies = 0, m3Cloths = 0;
    u32 m3Death = 0, m3DeathDynamic = 0, m3NotFinite = 0;
    for (const std::string& path : storage.actors) {
        const std::optional<std::vector<u8>> bytes = storage.provider.ReadFile(path);
        if (!bytes)
            continue;
        auto adapter = io::D3ModelAdapter::LoadActor(ContentRef::FromPath(path), *bytes, cache, /*lazyClips=*/true);
        if (!adapter || adapter->GetMeshes().empty())
            continue;
        ++read;
        // WDX_D3_PHYSICS_ALL: every actor, with physics or not, for what the
        // exports do without it.
        const bool all = !Env("WDX_D3_PHYSICS_ALL").empty();
        if (!all && !adapter->HasPhysicsRig() && adapter->GetClothOverlays().empty())
            continue;
        const auto began = std::chrono::steady_clock::now();
        io::WemExportResult exported = io::ExportModelToWem(*adapter, &storage.provider, io::WemExportOptions{});
        const f64 importMs = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - began).count();
        if (!exported.ok() || !exported.document)
            continue;
        const wem::Document& document = *exported.document;
        const u32 m = wem::D3Converter::FindAppearanceModel(document, adapter->AppearanceSno());
        if (m >= document.models.size())
            continue;
        const wem::Model& model = document.models[m];
        if (!all && model.physics.rigs.empty() && model.physics.cloths.empty())
            continue;
        ++figures;
        std::string rigs;
        for (const wem::PhysicsRig& rig : model.physics.rigs) {
            always += rig.start == wem::RigStart::Always ? 1u : 0u;
            onDeath += rig.start == wem::RigStart::OnDeath ? 1u : 0u;
            rigs += " '" + rig.name + "' (" + StartName(rig.start) + ", " + std::to_string(rig.bodies.size()) +
                    " bodies)";
        }

        const std::vector<u32> unbaked = wem::UnbakedPhysicsClips(document);
        wem::Document baked = document;
        wem::Diagnostics out;
        const auto bakeBegan = std::chrono::steady_clock::now();
        const u32 count = wem::BakeForExport(baked, &StagePhysics::OwnBakeHooks, {}, out, &unbaked);
        const f64 bakeMs =
            std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - bakeBegan).count();
        bakedClips += count;
        inSet += static_cast<u32>(unbaked.size());

        // The figure's size, from its bones at rest.
        const wem::Animator before(document, m), after(baked, m);
        wem::Pose rest;
        before.evaluate(wem::Mix{}, rest);
        f32 size = 0.0f;
        for (std::size_t i = 0; i < rest.frame.size(); ++i)
            for (std::size_t j = i + 1; j < rest.frame.size(); j += 5)
                size = std::max(size, (Origin(rest.frame[i]) - Origin(rest.frame[j])).length());
        const f32 moves = std::max(size * 0.01f, 1e-3f);

        // Each body: whether the bake takes it off its animation in some clip.
        std::vector<u8> moved(model.physics.bodies.size(), 0);
        std::vector<f32> clothTravel(model.physics.cloths.size(), 0.0f);
        bool finite = true;
        u32 modelDeath = 0;
        for (u32 c = 0; c < document.clips.size(); ++c) {
            const wem::Clip& clip = document.clips[c];
            if (clip.model != m || wem::IsGlobalLoop(clip))
                continue;
            ++clips;
            // Whether the clip collapses the actor: a rig's drop keyed in it.
            bool death = false;
            for (const wem::PhysicsRig& rig : model.physics.rigs)
                if (const wem::SubTrack* track =
                        wem::FindSubTrack(clip, wem::FindPhysicsChannel(model, rig.id, wem::Channel::PhysicsRagdoll)))
                    for (std::size_t v = 0; v + sizeof(f32) <= track->values.size(); v += sizeof(f32)) {
                        f32 value = 0.0f;
                        std::memcpy(&value, track->values.data() + v, sizeof(f32));
                        death = death || value >= 0.5f;
                    }
            modelDeath += death ? 1u : 0u;
            const bool set = std::find(unbaked.begin(), unbaked.end(), c) != unbaked.end();
            if (showClips)
                std::printf("[d3-export-bake]   clip '%s' %.2f s, flags %llx%s%s%s\n", clip.name.c_str(), clip.duration,
                            static_cast<unsigned long long>(clip.native.value("flags", 0)),
                            clip.looping ? " looping" : "", wem::BakeLoops(clip) ? " (bake loops it)" : "",
                            set ? " [bake set]" : "");
            if (!set)
                continue;
            for (f32 t = 0.0f; t <= clip.duration + 1e-4f; t += 1.0f / 30.0f) {
                wem::Mix mix;
                mix.plays.push_back(wem::Play{c, t, 1.0f, false});
                mix.globals = false;
                wem::Pose from, to;
                before.evaluate(mix, from);
                after.evaluate(mix, to);
                for (std::size_t b = 0; b < model.physics.bodies.size(); ++b) {
                    const u32 node = model.physics.bodies[b].node;
                    if (node >= from.frame.size() || node >= to.frame.size())
                        continue;
                    const Vector3f off = Origin(to.frame[node]) - Origin(from.frame[node]);
                    finite = finite && std::isfinite(off.x) && std::isfinite(off.y) && std::isfinite(off.z);
                    moved[b] |= off.length() > moves ? 1 : 0;
                }
                for (std::size_t k = 0; k < baked.models[m].physics.cloths.size(); ++k) {
                    const wem::Cloth& cloth = baked.models[m].physics.cloths[k];
                    std::vector<u32> vertices;
                    std::vector<Matrix44f> frames;
                    if (cloth.cage.mesh >= baked.models[m].meshes.size() ||
                        !wem::DriverParticlesAt(baked, m, cloth, c, t, to, vertices, frames))
                        continue;
                    const wem::Mesh& cage = baked.models[m].meshes[cloth.cage.mesh];
                    f32 now = 0.0f, authored = 0.0f;
                    Vector3f mean{0, 0, 0};
                    const std::span<const Vector3f> positions =
                        cage.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
                    for (std::size_t p = 0; p < vertices.size(); ++p) {
                        const Vector3f off = Origin(frames[p]) - Origin(wem::AnchoredFrame(cage, vertices[p], to));
                        finite = finite && std::isfinite(off.x) && std::isfinite(off.y) && std::isfinite(off.z);
                        clothTravel[k] = std::max(clothTravel[k], off.length());
                        now = std::max(now, off.length());
                        mean = mean + off * (1.0f / static_cast<f32>(vertices.size()));
                        if (vertices[p] < positions.size())
                            authored = std::max(authored, (Origin(frames[p]) - positions[vertices[p]]).length());
                    }
                    if (!Env("WDX_D3_PHYSICS_TRACE").empty() && k == 0)
                        std::printf("[d3-export-bake]   trace '%s' %.3f s: %zu particles, farthest %.3f, mean off "
                                    "(%.3f %.3f %.3f), farthest off authored %.3f\n",
                                    clip.name.c_str(), t, vertices.size(), now, mean.x, mean.y, mean.z, authored);
                }
            }
        }
        deathClips += modelDeath;
        u32 modelMoved = 0, keyed = 0;
        for (const u8 one : moved)
            modelMoved += one;
        for (const wem::Cloth& cloth : baked.models[m].physics.cloths)
            keyed += wem::FindClothDriverChannel(baked.models[m], cloth.id, 0, wem::Channel::ClothDriverTranslation) !=
                             wem::kInvalidIndex
                         ? 1u
                         : 0u;
        f32 farthest = 0.0f;
        for (const f32 travel : clothTravel)
            farthest = std::max(farthest, travel);
        bodies += static_cast<u32>(moved.size());
        bodiesMoved += modelMoved;
        cloths += static_cast<u32>(model.physics.cloths.size());
        clothsKeyed += keyed;
        // How far each cloth goes off its anchors' skin, against its free
        // particles' size: a Diablo III cloth hangs off it by design, so this
        // only finds one that flew away; `[.d3-cloth-parity]` is the measure.
        for (std::size_t k = 0; k < model.physics.cloths.size(); ++k) {
            const wem::Cloth& cloth = model.physics.cloths[k];
            if (cloth.cage.mesh >= model.meshes.size())
                continue;
            const wem::Mesh& cage = model.meshes[cloth.cage.mesh];
            Vector3f lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            for (const u32 v : wem::ClothDriversOf(model, cloth).vertices) {
                const Vector3f p = Origin(wem::AnchoredFrame(cage, v, rest));
                lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
                hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
            }
            const f32 extent = hi.x >= lo.x ? (hi - lo).length() : 0.0f;
            std::printf("[d3-export-bake]   cloth %zu: %zu free particles, size %.3f, farthest off its skin %.3f\n", k,
                        wem::ClothDriversOf(model, cloth).vertices.size(), extent, clothTravel[k]);
        }
        notFinite += finite ? 0u : 1u;
        std::printf("[d3-export-bake] %s (imported %.0f ms, baked %.0f ms):%s; %zu cloths; %zu clips, %u "
                    "collapse, %zu in the bake set, %u baked; %u of %zu bodies moved; %u cloths keyed, farthest %.3f "
                    "(size %.3f)%s\n",
                    path.c_str(), importMs, bakeMs, rigs.c_str(), model.physics.cloths.size(), document.clips.size(),
                    modelDeath, unbaked.size(), count, modelMoved, moved.size(), keyed, farthest, size,
                    finite ? "" : " NOT FINITE");

        if (mdxArm) {
            StagePhysics stages;
            const wem::StageHooks hooks = stages.Hooks();
            io::MdxExportOptions mdx;
            mdx.stageHooks = &hooks;
            mdx.bakePhysics = true;
            mdx.bakeHooksFor = &StagePhysics::OwnBakeHooks;
            const io::MdxExportResult written = io::ConvertWemToMdx(document, mdx);
            usize errors = 0, asBones = 0;
            for (const wem::Diagnostic& d : written.diagnostics.all()) {
                errors += d.severity == wem::Severity::Error ? 1u : 0u;
                asBones += d.message.find("bones made from its drivers") != std::string::npos ? 1u : 0u;
            }
            // The written vertices the made bones carry, a D3 cloth's named
            // after the section it draws in: a bone none leans on is only keys.
            std::set<u32> made;
            usize carried = 0;
            if (written.ok()) {
                for (const wem::Cloth& cloth : model.physics.cloths)
                    for (const wem::ClothBinding& binding : cloth.bindings) {
                        const wem::SectionRef& at = binding.section;
                        if (at.mesh >= model.meshes.size() || at.section >= model.meshes[at.mesh].sections.size())
                            continue;
                        const std::string stem = model.meshes[at.mesh].sections[at.section].name + "_";
                        for (const auto& bone : written.model->bones)
                            if (bone.node.name.rfind(stem, 0) == 0)
                                made.insert(bone.node.objectId);
                    }
                for (const auto& geoset : written.model->geosets) {
                    for (std::size_t v = 0; v * 8 + 7 < geoset.skinData.size(); ++v) {
                        bool on = false;
                        for (std::size_t k = 0; k < 4; ++k) {
                            const u16 slot = geoset.skinData[v * 8 + k];
                            on = on || (geoset.skinData[v * 8 + 4 + k] != 0 && slot < geoset.matrixIndices.size() &&
                                        made.count(geoset.matrixIndices[slot]) != 0);
                        }
                        carried += on ? 1u : 0u;
                    }
                }
            }
            std::printf("[d3-export-bake]   .mdx %s%s, %zu bones, %zu cloths as bones, %zu made bones carrying %zu "
                        "vertices, %zu errors\n",
                        written.ok() ? "written" : "FAILED: ", written.error.c_str(),
                        written.ok() ? written.model->bones.size() : usize{0}, asBones, made.size(), carried, errors);
            mdxFailed += written.ok() ? 0u : 1u;
            mdxErrors += static_cast<u32>(errors);
            mdxIdle += !made.empty() && carried == 0 ? 1u : 0u;
        }

        if (m3Arm) {
            M3ExportRequest request;
            const std::string stem = fs::path(path).stem().string();
            request.subject = {adapter.get(), &storage.provider, temp / (stem + ".m3"), stem};
            request.options.textures = false;
            const M3ExportReport report = ExportModelAsM3(request);
            if (!report.ok) {
                std::printf("[d3-export-bake]   .m3 FAILED: %s\n", report.error.c_str());
                ++m3Failed;
                continue;
            }
            m3Checks += static_cast<u32>(report.checks.size());
            for (const std::string& broken : report.checks)
                std::printf("[d3-export-bake]   .m3 check %s\n", broken.c_str());
            const std::vector<u8> written = ReadAll(request.subject.outPath);
            const m3client::Report gv = m3client::Check(std::span<const u8>(written.data(), written.size()), true);
            m3Problems += static_cast<u32>(gv.problems.size());
            for (const std::string& problem : gv.problems)
                std::printf("[d3-export-bake]   .m3 G-V %s\n", problem.c_str());
            auto loaded = io::M3ModelAdapter::Load(ContentRef::FromPath(request.subject.outPath.string()),
                                                   std::span<const u8>(written.data(), written.size()));
            if (!loaded) {
                std::printf("[d3-export-bake]   .m3 written, draws nothing\n");
                continue;
            }
            const auto& m3 = loaded->SourceModel();
            m3Bodies += m3.rigidBodies.empty() ? 0u : 1u;
            m3Cloths += static_cast<u32>(m3.clothPhysics.size());
            const auto sequences = loaded->GetSequences();
            u32 dead = 0, dynamic = 0;
            bool runFinite = true;
            for (std::size_t s = 0; s < sequences.size(); ++s) {
                if (!wem::IsDeathClipName(std::string(sequences[s].name.c_str())))
                    continue;
                const Run run = Simulate(*loaded, s, 300);
                ++dead;
                dynamic += run.wentDynamic ? 1u : 0u;
                runFinite = runFinite && run.finite;
            }
            m3Death += dead;
            m3DeathDynamic += dynamic;
            m3NotFinite += runFinite ? 0u : 1u;
            std::printf("[d3-export-bake]   .m3 %zu bodies, %zu joints, %zu cloths, %zu checks broken, %zu G-V; %u "
                        "Death clips, %u go dynamic%s\n",
                        m3.rigidBodies.size(), m3.physicsJoints.size(), m3.clothPhysics.size(), report.checks.size(),
                        gv.problems.size(), dead, dynamic, runFinite ? "" : " NOT FINITE");
        }
    }
    std::printf("[d3-export-bake] %u actors read, %u with physics; rigs %u always, %u on death; %u clips, %u "
                "collapse, %u in the bake set, %u baked; %u of %u bodies moved by the bake; %u cloths, %u keyed; "
                "%u not finite\n",
                read, figures, always, onDeath, clips, deathClips, inSet, bakedClips, bodiesMoved, bodies, cloths,
                clothsKeyed, notFinite);
    if (mdxArm)
        std::printf("[d3-export-bake] .mdx: %u failed, %u errors, %u with cloth bones carrying nothing\n", mdxFailed,
                    mdxErrors, mdxIdle);
    if (m3Arm)
        std::printf("[d3-export-bake] .m3: %u failed, %u G-V problems, %u checks broken, %u with bodies, %u cloths; "
                    "%u Death clips, %u go dynamic; %u not finite\n",
                    m3Failed, m3Problems, m3Checks, m3Bodies, m3Cloths, m3Death, m3DeathDynamic, m3NotFinite);
    CHECK(figures > 0);
    CHECK(notFinite == 0);
    CHECK(mdxFailed == 0);
    CHECK(mdxIdle == 0);
    CHECK(m3Failed == 0);
}

// The viewer's `.mdx` export of each actor, its bake on, timed stage by stage:
// what the export dialog's bar says, and how long each stage lasts.
// WDX_D3_PHYSICS_REDUCE adds the dialog's Reduce keys at that percent;
// WDX_D3_PHYSICS_CLOTH picks its Cloth detail (0 Low to 4 Full detail);
// WDX_D3_PHYSICS_WEM writes the actor as a .wem beside it.
// A baked cloth drawn three ways against the bake's own drawing: its drivers
// once the rig is restated for Warcraft III (pivot-relative), and its made
// bones at Medium and at Full detail. Each says the farthest and the RMS a
// drawn vertex is off, over the clips' 30 Hz steps (WDX_D3_PHYSICS_CLIPS of
// them an actor, 2 by default).
TEST_CASE("a Diablo III cloth drawn after the rig is restated for Warcraft III", "[.d3-cloth-restate]") {
    Storage storage;
    REQUIRE(storage.Open());
    io::D3SnoCache cache(&storage.provider);
    const u32 perActor = Env("WDX_D3_PHYSICS_CLIPS").empty() ? 2u : std::atoi(Env("WDX_D3_PHYSICS_CLIPS").c_str());
    u32 compared = 0;
    for (const std::string& path : storage.actors) {
        const std::optional<std::vector<u8>> bytes = storage.provider.ReadFile(path);
        if (!bytes)
            continue;
        auto adapter = io::D3ModelAdapter::LoadActor(ContentRef::FromPath(path), *bytes, cache, /*lazyClips=*/true);
        if (!adapter || adapter->GetMeshes().empty() || adapter->GetClothOverlays().empty())
            continue;
        io::WemExportResult exported = io::ExportModelToWem(*adapter, &storage.provider, io::WemExportOptions{});
        if (!exported.ok() || !exported.document)
            continue;
        const u32 m = wem::D3Converter::FindAppearanceModel(*exported.document, adapter->AppearanceSno());
        if (m >= exported.document->models.size() || exported.document->models[m].physics.cloths.empty())
            continue;
        const std::vector<u32> unbaked = wem::UnbakedPhysicsClips(*exported.document);
        wem::Document baked = *exported.document;
        wem::Diagnostics ignored;
        wem::BakeForExport(baked, &StagePhysics::OwnBakeHooks, {}, ignored, &unbaked);
        std::vector<u32> clips;
        for (const u32 c : unbaked)
            if (baked.clips[c].model == m && clips.size() < perActor)
                clips.push_back(c);

        // What each stage draws of cloth `k` in clip `c` at `t`, by vertex.
        const auto drivers = [&](const wem::Document& document, std::size_t k, u32 c, f32 t) {
            std::map<u32, Vector3f> out;
            wem::Mix mix;
            mix.plays.push_back(wem::Play{c, t, 1.0f, false});
            mix.globals = false;
            wem::Pose pose;
            wem::Animator(document, m).evaluate(mix, pose);
            const wem::Cloth& cloth = document.models[m].physics.cloths[k];
            std::vector<u32> vertices;
            std::vector<Matrix44f> frames;
            if (!wem::DriverParticlesAt(document, m, cloth, c, t, pose, vertices, frames))
                return out;
            const wem::ClothDrawn drawn = wem::SkinClothDrawn(document.models[m], cloth, vertices, frames);
            for (std::size_t i = 0; i < drawn.vertices.size(); ++i)
                out[drawn.vertices[i]] = drawn.positions[i];
            return out;
        };
        const auto skinned = [&](const wem::Document& document, u32 mesh, const std::map<u32, Vector3f>& at, u32 c,
                                 f32 t) {
            std::map<u32, Vector3f> out;
            wem::Mix mix;
            mix.plays.push_back(wem::Play{c, t, 1.0f, false});
            mix.globals = false;
            wem::Pose pose;
            wem::Animator(document, m).evaluate(mix, pose);
            const wem::Mesh& drawn = document.models[m].meshes[mesh];
            const auto positions =
                drawn.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
            for (const auto& [v, ignoredAt] : at) {
                Vector3f sum{0, 0, 0};
                f32 total = 0.0f;
                if (v < drawn.skin.vertexCount() && v < positions.size())
                    for (const wem::geom::Influence& influence : drawn.skin.forVertex(v))
                        if (influence.bone < pose.skinning.size()) {
                            sum = sum + transform_point(positions[v], pose.skinning[influence.bone]) * influence.weight;
                            total += influence.weight;
                        }
                if (total > 0.0f)
                    out[v] = sum / total;
            }
            return out;
        };
        const auto apart = [](const std::map<u32, Vector3f>& want, const std::map<u32, Vector3f>& got, f64& sum,
                              u32& n, f32& worst) {
            for (const auto& [v, at] : want)
                if (const auto found = got.find(v); found != got.end()) {
                    const f32 d = (found->second - at).length();
                    sum += static_cast<f64>(d) * d;
                    worst = std::max(worst, d);
                    ++n;
                }
        };

        wem::Document restated = baked;
        wem::RetargetSkeleton(restated, wem::ProfileId::Wc3Reforged);
        std::array<wem::Document, 2> made{restated, restated};
        static constexpr wem::ClothDetail kTiers[2] = {wem::ClothDetail::Medium, wem::ClothDetail::Full};
        for (u32 i = 0; i < 2; ++i)
            wem::ExpandClothToBones(made[i], wem::ProfileId::Wc3Reforged, ignored, {kTiers[i]});
        for (std::size_t k = 0; k < baked.models[m].physics.cloths.size(); ++k) {
            const u32 mesh = baked.models[m].physics.cloths[k].cage.mesh;
            f64 sums[3] = {};
            u32 counts[3] = {};
            f32 worst[3] = {};
            for (const u32 c : clips) {
                for (f32 t = 0.0f; t <= baked.clips[c].duration + 1e-4f; t += 1.0f / 30.0f) {
                    const std::map<u32, Vector3f> truth = drivers(baked, k, c, t);
                    apart(truth, drivers(restated, k, c, t), sums[0], counts[0], worst[0]);
                    for (u32 i = 0; i < 2; ++i)
                        apart(truth, skinned(made[i], mesh, truth, c, t), sums[1 + i], counts[1 + i], worst[1 + i]);
                }
            }
            static constexpr const char* kStages[3] = {"restated", "Medium bones", "Full bones"};
            for (u32 s = 0; s < 3; ++s)
                std::printf("[d3-cloth-restate] %s cloth %zu %-12s %u points, %.3f RMS, %.3f at most\n", path.c_str(), k,
                            kStages[s], counts[s], counts[s] ? std::sqrt(sums[s] / counts[s]) : 0.0, worst[s]);
            // The restatement carries the drivers with their holder: what it
            // draws is the bake's (a wing bone's rest is not its bind).
            CHECK(worst[0] < 0.01f);
            ++compared;
        }
    }
    CHECK(compared > 0);
}

TEST_CASE("how long a Diablo III actor's export to Warcraft III takes", "[.d3-export-time]") {
    Storage storage;
    REQUIRE(storage.Open());
    io::D3SnoCache cache(&storage.provider);
    const fs::path temp = fs::temp_directory_path() / "d3_physics_export_time";
    fs::create_directories(temp);
    for (const std::string& path : storage.actors) {
        const std::optional<std::vector<u8>> bytes = storage.provider.ReadFile(path);
        if (!bytes)
            continue;
        auto adapter = io::D3ModelAdapter::LoadActor(ContentRef::FromPath(path), *bytes, cache, /*lazyClips=*/true);
        if (!adapter || adapter->GetMeshes().empty() ||
            (!adapter->HasPhysicsRig() && adapter->GetClothOverlays().empty()))
            continue;
        // WDX_D3_PHYSICS_WEM: the actor as Export to WEM writes it beside the
        // .mdx, for the viewer to open.
        if (!Env("WDX_D3_PHYSICS_WEM").empty()) {
            const io::WemExportResult held = io::ExportModelToWem(*adapter, &storage.provider, io::WemExportOptions{});
            CHECK((held.ok() && held.document &&
                   io::WriteWemDocument(*held.document, temp / (fs::path(path).stem().string() + ".wem"))));
        }
        static constexpr const char* kStages[] = {"converting",  "baking textures",  "baking physics", "reducing keys",
                                                  "preparing", "writing textures", "writing"};
        const auto began = std::chrono::steady_clock::now();
        const auto now = [&] {
            return std::chrono::duration<f64>(std::chrono::steady_clock::now() - began).count();
        };
        f64 stageAt = 0.0;
        int stage = -1;
        u32 last = 0;
        io::ExportProgress progress;
        progress.stage = [&](io::ExportStage at, u32 total) {
            const f64 t = now();
            if (stage >= 0)
                std::printf("[d3-export-time]   %-16s %7.2f s (%u steps)\n", kStages[stage], t - stageAt, last);
            stage = static_cast<int>(at);
            stageAt = t;
            last = total;
        };
        progress.step = [&](u32 done) { last = std::max(last, done); };
        MdxExportRequest request;
        const std::string stem = fs::path(path).stem().string();
        request.subject.source = adapter.get();
        request.subject.provider = &storage.provider;
        request.subject.outPath = temp / (stem + ".mdx");
        request.subject.modelName = stem;
        request.subject.progress = &progress;
        request.options.textures = false;
        request.options.bakePhysics = true;
        if (const std::string percent = Env("WDX_D3_PHYSICS_REDUCE"); !percent.empty())
            request.options.reduceKeysPercent = static_cast<f32>(std::atof(percent.c_str()));
        if (const std::string tier = Env("WDX_D3_PHYSICS_CLOTH"); !tier.empty())
            request.options.clothDetail = static_cast<wem::ClothDetail>(std::atoi(tier.c_str()));
        const MdxExportReport report = ExportModelAsMdx(request);
        progress.stage(io::ExportStage::Writing, 0);
        std::printf("[d3-export-time] %s: %s in %.2f s\n", path.c_str(), report.ok ? "written" : report.error.c_str(),
                    now());
        for (const wem::Diagnostic& d : report.diagnostics.all())
            if (d.message.find("bones made from its drivers") != std::string::npos)
                std::printf("[d3-export-time]   %s\n", d.message.c_str());
        CHECK(report.ok);
    }
}

// The game's own cloth solver on each cloth of an actor at rest, its free
// vertices measured off their authored places as the bake's are off their
// skin: what `[.d3-export-bake]`'s cloth travel is compared with.
TEST_CASE("Diablo III's own cloth solver at rest, for the bake's travel", "[.d3-cloth-rest]") {
    namespace d3p = renderer::profiles::diablo3;
    Storage storage;
    REQUIRE(storage.Open());
    io::D3SnoCache cache(&storage.provider);
    u32 measured = 0;
    for (const std::string& path : storage.actors) {
        const std::optional<std::vector<u8>> bytes = storage.provider.ReadFile(path);
        if (!bytes)
            continue;
        auto adapter = io::D3ModelAdapter::LoadActor(ContentRef::FromPath(path), *bytes, cache, /*lazyClips=*/true);
        if (!adapter)
            continue;
        const auto& app = adapter->SourceAppearance();
        const std::vector<d3p::D3ClothPiece> pieces = d3p::D3FindClothPieces(app, adapter->LookIndex());
        u32 k = 0;
        for (const d3p::D3ClothPiece& piece : pieces) {
            if (piece.subObject < 0 || static_cast<std::size_t>(piece.subObject) >= app.tGeoSet0.arSubObjects.size())
                continue;
            const auto& sub = app.tGeoSet0.arSubObjects[static_cast<std::size_t>(piece.subObject)];
            const auto* variant = io::D3VariantFor(app, sub, adapter->LookIndex());
            const auto clt = variant && variant->snoCloth.id >= 0 ? cache.Cloth(variant->snoCloth.id) : nullptr;
            std::optional<d3p::D3ClothDef> def = d3p::D3BuildCloth(sub, clt.get());
            if (!def)
                continue;
            d3p::D3ClothSolver solver(std::move(*def));
            const std::vector<Matrix44f> skin(app.arBones.size() + 1, Matrix44f::identity());
            solver.UpdateDrivingBones(skin);
            std::vector<Vector3f> authored;
            for (const auto& vertex : solver.Vertices())
                authored.push_back(vertex.position);
            const std::size_t first = static_cast<std::size_t>(solver.Def().firstFreeVertex);
            const auto farthest = [&] {
                f32 out = 0.0f;
                for (std::size_t v = first; v < solver.Vertices().size(); ++v)
                    out = std::max(out, (solver.Vertices()[v].position - authored[v]).length());
                return out;
            };
            Vector3f lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            for (std::size_t v = first; v < authored.size(); ++v) {
                lo = {std::min(lo.x, authored[v].x), std::min(lo.y, authored[v].y), std::min(lo.z, authored[v].z)};
                hi = {std::max(hi.x, authored[v].x), std::max(hi.y, authored[v].y), std::max(hi.z, authored[v].z)};
            }
            solver.Presettle();
            const f32 settled = farthest();
            f32 most = settled;
            for (int step = 0; step < 180; ++step) {
                solver.UpdateDrivingBones(skin);
                solver.Advance(1.0f / 60.0f);
                most = std::max(most, farthest());
            }
            std::printf("[d3-cloth-rest] %s cloth %u: %zu free vertices, size %.3f; off authored %.3f presettled, "
                        "%.3f at most over 3 s\n",
                        path.c_str(), k++, authored.size() - first, hi.x >= lo.x ? (hi - lo).length() : 0.0f, settled,
                        most);
            ++measured;
        }
    }
    CHECK(measured > 0);
}

// The bake's cloth against the game's own solver on the same clip, particle by
// particle: each pair joined by where the two stand authored.
TEST_CASE("an export's cloth bake against Diablo III's own solver", "[.d3-cloth-parity]") {
    namespace d3p = renderer::profiles::diablo3;
    Storage storage;
    REQUIRE(storage.Open());
    io::D3SnoCache cache(&storage.provider);
    const u32 perActor = Env("WDX_D3_PHYSICS_CLIPS").empty() ? 2u : std::atoi(Env("WDX_D3_PHYSICS_CLIPS").c_str());
    u32 compared = 0;
    for (const std::string& path : storage.actors) {
        const std::optional<std::vector<u8>> bytes = storage.provider.ReadFile(path);
        if (!bytes)
            continue;
        auto adapter = io::D3ModelAdapter::LoadActor(ContentRef::FromPath(path), *bytes, cache, /*lazyClips=*/true);
        if (!adapter || adapter->GetMeshes().empty())
            continue;
        const auto& app = adapter->SourceAppearance();
        const std::vector<d3p::D3ClothPiece> pieces = d3p::D3FindClothPieces(app, adapter->LookIndex());
        if (pieces.empty())
            continue;
        // Each piece's authored particles, in the solver's order.
        std::vector<std::vector<Vector3f>> seeds;
        for (const d3p::D3ClothPiece& piece : pieces) {
            std::vector<Vector3f> one;
            if (piece.subObject >= 0 && static_cast<std::size_t>(piece.subObject) < app.tGeoSet0.arSubObjects.size()) {
                const auto& sub = app.tGeoSet0.arSubObjects[static_cast<std::size_t>(piece.subObject)];
                const auto* variant = io::D3VariantFor(app, sub, adapter->LookIndex());
                const auto clt = variant && variant->snoCloth.id >= 0 ? cache.Cloth(variant->snoCloth.id) : nullptr;
                if (std::optional<d3p::D3ClothDef> def = d3p::D3BuildCloth(sub, clt.get())) {
                    for (const auto& vertex : def->vertices)
                        one.push_back(vertex.position);
                    const d3p::D3ClothParams& t = def->params;
                    std::printf("[d3-cloth-parity] %s cloth %zu tuning: relax %d, mass %.3f, skin blend %.3f, stretch "
                                "%.3f/%.3f, bend %.3f, drag %.3f, gravity %.3f, root %.3f, damping %.3f/%.3f, flags "
                                "%x; %zu vertices (%d pinned), %zu stretch, %zu bend, %zu driving bones\n",
                                path.c_str(), seeds.size(), t.relaxIterations, t.mass, t.skinBlendRate,
                                t.stretchStiffness0, t.stretchStiffness1, t.bendStiffness, t.dragCoefficient,
                                t.gravity - 43.2f, t.rootStiffness, t.linearDamping, t.contactDamping, t.flags,
                                def->vertices.size(), def->firstFreeVertex, def->stretch.size(), def->bend.size(),
                                def->drivingBones.size());
                }
            }
            seeds.push_back(std::move(one));
        }
        io::WemExportResult exported = io::ExportModelToWem(*adapter, &storage.provider, io::WemExportOptions{});
        if (!exported.ok() || !exported.document)
            continue;
        const wem::Document& document = *exported.document;
        const u32 m = wem::D3Converter::FindAppearanceModel(document, adapter->AppearanceSno());
        if (m >= document.models.size() || document.models[m].physics.cloths.empty())
            continue;
        const wem::Model& model = document.models[m];
        // Each piece's cloth in the document, by the section its sub-object
        // became, and its place among the stage's pieces, which are the ones
        // that build.
        std::vector<i32> wemOf(pieces.size(), -1), gameOf(pieces.size(), -1);
        for (std::size_t i = 0, built = 0; i < pieces.size(); ++i) {
            if (!seeds[i].empty())
                gameOf[i] = static_cast<i32>(built++);
            const std::string& named = app.tGeoSet0.arSubObjects[static_cast<std::size_t>(pieces[i].subObject)].szName;
            for (std::size_t k = 0; k < model.physics.cloths.size(); ++k) {
                const wem::Cloth& cloth = model.physics.cloths[k];
                if (!cloth.bindings.empty() && cloth.bindings[0].section.mesh < model.meshes.size() &&
                    cloth.bindings[0].section.section < model.meshes[cloth.bindings[0].section.mesh].sections.size() &&
                    model.meshes[cloth.bindings[0].section.mesh].sections[cloth.bindings[0].section.section].name ==
                        named)
                    wemOf[i] = static_cast<i32>(k);
            }
        }
        const auto sequences = adapter->GetSequences();
        const std::vector<i32> parents = adapter->GetSkeleton().nodeParents;
        u32 done = 0;
        for (std::size_t s = 0; s < sequences.size() && done < perActor; ++s) {
            std::string name = sequences[s].name.c_str();
            if (const std::size_t tag = name.find(" (Tag_"); tag != std::string::npos)
                name.resize(tag);
            const u32 clip = wem::FindClipNamed(document, m, name);
            if (clip == wem::kInvalidIndex || document.clips[clip].duration < 0.5f)
                continue;
            ++done;
            wem::Document baked = document;
            // WDX_D3_CLOTH_TRY: a translation of the game's tuning tried on the
            // copy over the import's (0 = no tracking, s = stretch 1, b = bend 1).
            const std::string tried = Env("WDX_D3_CLOTH_TRY");
            for (std::size_t k = 0; k < pieces.size(); ++k) {
                if (wemOf[k] < 0)
                    continue;
                wem::Cloth& cloth = baked.models[m].physics.cloths[static_cast<std::size_t>(wemOf[k])];
                if (tried.find('0') != std::string::npos && cloth.sc2)
                    cloth.sc2->tracking = 0.0f;
                if (tried.find('s') != std::string::npos)
                    cloth.stretchStiffness = 1.0f;
                if (tried.find('b') != std::string::npos)
                    cloth.bendStiffness = 1.0f;
            }
            wem::Diagnostics out;
            const std::vector<u32> only{clip};
            wem::BakeForExport(baked, &StagePhysics::OwnBakeHooks, {}, out, &only);
            const wem::Animator after(baked, m);

            renderer::animation::PoseStageList stages;
            adapter->CreatePoseStages(stages);
            renderer::animation::PoseStageContext ctx;
            ctx.nodeParents = parents;
            ctx.frameDtMs = 16;
            const f32 duration = document.clips[clip].duration;
            const u32 cloths = static_cast<u32>(pieces.size());
            std::vector<f32> worst(cloths, 0.0f), sum(cloths, 0.0f), gameOff(cloths, 0.0f), bakeOff(cloths, 0.0f);
            std::vector<u32> samples(cloths, 0);
            std::vector<f32> pinnedApart(cloths, 0.0f), freeApart(cloths, 0.0f);
            f32 poseApart = 0.0f;
            std::vector<f32> matched(cloths, 0.0f);
            for (i32 ms = 0; ms <= static_cast<i32>(duration * 1000.0f); ms += 16) {
                ClipRef at;
                at.sequence = static_cast<i32>(s);
                at.timeMs = ms;
                at.elapsedMs = ms;
                renderer::model::FrameState fs = adapter->Evaluate(PoseRequest::OneClip(at));
                for (auto& stage : stages)
                    stage->Run(fs, ctx);
                wem::Mix mix;
                mix.plays.push_back(wem::Play{clip, static_cast<f32>(ms) / 1000.0f, 1.0f, false});
                mix.globals = false;
                wem::Pose pose;
                after.evaluate(mix, pose);
                for (u32 n = 0; n < model.nodes.size() && n < pose.frame.size(); ++n)
                    for (std::size_t b = 0; b < app.arBones.size() && b < fs.boneWorldMatrices.size(); ++b)
                        if (app.arBones[b].szName == model.nodes.nodes[n].name)
                            poseApart = std::max(poseApart, (Origin(pose.frame[n]) - Origin(fs.boneWorldMatrices[b])).length());
                for (u32 k = 0; k < cloths; ++k) {
                    if (wemOf[k] < 0 || gameOf[k] < 0)
                        continue;
                    const wem::Cloth& cloth = baked.models[m].physics.cloths[static_cast<std::size_t>(wemOf[k])];
                    const std::vector<Vector3f>& particles = fs.clothParticles.size() > static_cast<std::size_t>(gameOf[k])
                                                                 ? fs.clothParticles[static_cast<std::size_t>(gameOf[k])]
                                                                 : std::vector<Vector3f>{};
                    std::vector<u32> vertices;
                    std::vector<Matrix44f> frames;
                    if (particles.empty() || seeds[k].empty() ||
                        !wem::DriverParticlesAt(baked, m, cloth, clip, static_cast<f32>(ms) / 1000.0f, pose, vertices,
                                                frames))
                        continue;
                    const wem::Mesh& cage = baked.models[m].meshes[cloth.cage.mesh];
                    const std::span<const Vector3f> positions =
                        cage.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
                    for (std::size_t p = 0; p < vertices.size(); ++p) {
                        if (vertices[p] >= positions.size())
                            continue;
                        std::size_t best = 0;
                        f32 nearest = 1e30f;
                        for (std::size_t g = 0; g < seeds[k].size(); ++g)
                            if (const f32 d = (seeds[k][g] - positions[vertices[p]]).length(); d < nearest)
                                nearest = d, best = g;
                        if (best >= particles.size())
                            continue;
                        matched[k] = std::max(matched[k], nearest);
                        const Vector3f game = particles[best];
                        const Vector3f bake = Origin(frames[p]);
                        const std::span<const u8> movable =
                            cage.attributes.get<u8>(wem::geom::names::kClothMovable, wem::geom::Domain::Vertex);
                        const bool pinned = vertices[p] < movable.size() && movable[vertices[p]] == 0;
                        f32& apart = pinned ? pinnedApart[k] : freeApart[k];
                        apart = std::max(apart, (game - bake).length());
                        worst[k] = std::max(worst[k], (game - bake).length());
                        sum[k] += (game - bake).length();
                        ++samples[k];
                        gameOff[k] = std::max(gameOff[k], (game - seeds[k][best]).length());
                        bakeOff[k] = std::max(bakeOff[k], (bake - positions[vertices[p]]).length());
                    }
                }
            }
            std::printf("[d3-cloth-parity] %s '%s': bones apart %.3f at most\n", path.c_str(), name.c_str(), poseApart);
            for (u32 k = 0; k < cloths; ++k)
                std::printf("[d3-cloth-parity] %s '%s' cloth %u: game and bake apart %.3f on average, %.3f at most; "
                            "off authored the game %.3f, the bake %.3f; pinned apart %.3f, free %.3f; paired within %.4f\n",
                            path.c_str(), name.c_str(), k, samples[k] ? sum[k] / static_cast<f32>(samples[k]) : 0.0f,
                            worst[k], gameOff[k], bakeOff[k], pinnedApart[k], freeApart[k], matched[k]);
            ++compared;
        }
    }
    CHECK(compared > 0);
}

// Where a cloth particle stands authored, two ways: the cloth block's own
// position and the mesh vertex it names (`nMeshVertexIndex`), which is what
// the game seeds it from.
TEST_CASE("Diablo III's cloth particles against the mesh vertices they name", "[.d3-cloth-seed]") {
    Storage storage;
    REQUIRE(storage.Open());
    io::D3SnoCache cache(&storage.provider);
    u32 blocks = 0, apartBlocks = 0;
    for (const std::string& path : storage.actors) {
        const std::optional<std::vector<u8>> bytes = storage.provider.ReadFile(path);
        if (!bytes)
            continue;
        auto adapter = io::D3ModelAdapter::LoadActor(ContentRef::FromPath(path), *bytes, cache, /*lazyClips=*/true);
        if (!adapter)
            continue;
        const auto& app = adapter->SourceAppearance();
        for (const auto& sub : app.tGeoSet0.arSubObjects) {
            if (sub.arClothData.empty())
                continue;
            const auto& cloth = sub.arClothData.front();
            f32 pinned = 0.0f, free = 0.0f;
            u32 apart = 0, unnamed = 0;
            for (const auto& v : cloth.arVertices) {
                if (v.nMeshVertexIndex < 0 || static_cast<std::size_t>(v.nMeshVertexIndex) >= sub.arVertices.size()) {
                    ++unnamed;
                    continue;
                }
                const f32 d = (sub.arVertices[static_cast<std::size_t>(v.nMeshVertexIndex)].vPosition - v.vPosition).length();
                (v.flInvMass == 0.0f ? pinned : free) = std::max(v.flInvMass == 0.0f ? pinned : free, d);
                apart += d > 1e-3f ? 1u : 0u;
            }
            ++blocks;
            apartBlocks += apart != 0 ? 1u : 0u;
            std::printf("[d3-cloth-seed] %s '%s': %zu particles, %u apart (pinned up to %.4f, free up to %.4f), %u name "
                        "no mesh vertex\n",
                        path.c_str(), sub.szName.c_str(), cloth.arVertices.size(), apart, pinned, free, unnamed);
        }
    }
    std::printf("[d3-cloth-seed] %u cloth blocks, %u with a particle off its mesh vertex\n", blocks, apartBlocks);
    CHECK(blocks > 0);
}

// Where the collapse event (trigger type 27) is fired from: an animation's
// keyed attachments, or the actor's own messages.
TEST_CASE("where Diablo III fires its collapse", "[.d3-ragdoll-events]") {
    Storage storage;
    REQUIRE(storage.Open());
    io::D3SnoCache cache(&storage.provider);
    constexpr i32 kRagdoll = 27;
    u32 actors = 0, withRig = 0, byAnim = 0, byMessage = 0, rigNoEvent = 0;
    std::map<i32, u32> messages;
    for (const std::string& path : storage.actors) {
        const std::optional<std::vector<u8>> bytes = storage.provider.ReadFile(path);
        if (!bytes)
            continue;
        auto adapter = io::D3ModelAdapter::LoadActor(ContentRef::FromPath(path), *bytes, cache, /*lazyClips=*/true);
        if (!adapter || !adapter->SourceActor())
            continue;
        ++actors;
        const auto& actor = *adapter->SourceActor();
        u32 fromMessage = 0, fromAnim = 0;
        for (const auto& event : actor.arMsgTriggeredEvents)
            if (event.tEvent.eTriggerType == kRagdoll) {
                ++fromMessage;
                ++messages[event.eMessageType];
            }
        std::string clips;
        if (const auto set = actor.snoAnimSet.id >= 0 ? cache.AnimSet(actor.snoAnimSet.id) : nullptr)
            for (const auto& entry : set->tCoreTagMap) {
                const auto anim = entry.snoAnim.valid() ? cache.Anim(entry.snoAnim.id) : nullptr;
                if (!anim)
                    continue;
                for (const auto& permutation : anim->arPermutations)
                    for (const auto& attachment : permutation.arAttachments)
                        if (attachment.tEvent.eTriggerType == kRagdoll) {
                            ++fromAnim;
                            if (clips.size() < 200)
                                clips += " " + permutation.szName + "@" + std::to_string(attachment.flFrame);
                        }
            }
        const bool rig = adapter->HasPhysicsRig();
        withRig += rig ? 1u : 0u;
        byAnim += fromAnim != 0 ? 1u : 0u;
        byMessage += fromMessage != 0 ? 1u : 0u;
        rigNoEvent += rig && fromAnim == 0 && fromMessage == 0 ? 1u : 0u;
        if (fromAnim != 0 || fromMessage != 0 || rig)
            std::printf("[d3-ragdoll-events] %s: rig %s, %u by animation, %u by message;%s\n", path.c_str(),
                        rig ? "yes" : "no", fromAnim, fromMessage, clips.c_str());
    }
    std::string named;
    for (const auto& [message, count] : messages)
        named += " " + std::to_string(message) + " x" + std::to_string(count);
    std::printf("[d3-ragdoll-events] %u actors, %u with a rig; collapse fired by an animation in %u, by a message in %u "
                "(messages:%s); %u with a rig and no collapse event\n",
                actors, withRig, byAnim, byMessage, named.c_str(), rigNoEvent);
    CHECK(actors > 0);
}

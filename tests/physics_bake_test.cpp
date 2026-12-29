// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow
//
// Physics baked into clips (EDIT_MODE_PHYSICS_BAKE_DESIGN.md). `[.bake-g0]` is
// G-B0: what the census figures export today, hashed, so the phases that change
// the driver and the crossings are measured against it.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "edit/anim_channels.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_clips.h"
#include "edit/node_edits.h"
#include "edit/physics_edits.h"
#include "edit/physics_problems.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_simulate.h"
#include "export/export_clips.h"
#include "export/export_common.h"
#include "export/mdx_export.h"
#include "export/pose_stage_physics.h"
#include "io/file_content_provider.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "edit/physics_game_line.h"
#include "physics_humanoid.h"
#include "physics_warrior.h"

#include <whiteout/models/cross/m2_wc3_sequences.h>
#include <whiteout/models/m2/animation_names.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/mdx/writer.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/detach.h>
#include <whiteout/models/wem/anim/key_reduce.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/detect.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace whiteout;
using namespace whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

/// A census list's figure: a path on disk, or a war3.w3mod path read from the
/// install at the tier its folder names.
std::optional<Document> ReadFigure(const std::string& path, std::optional<flakes::io::FileContentProvider>& provider) {
    const std::size_t mod = path.find("war3.w3mod/");
    if (!fs::exists(path) && mod != std::string::npos) {
        std::string inside = path.substr(mod + 11);
        const bool hd = inside.rfind("_hd.w3mod/", 0) == 0;
        if (hd)
            inside = inside.substr(10);
        if (!provider) {
            provider.emplace();
            provider->SetGame(flakes::ProductId::Wc3);
            if (!provider->HasCasc())
                return std::nullopt;
        }
        provider->SetArtTier(hd ? flakes::Wc3ArtTier::Reforged : flakes::Wc3ArtTier::Classic);
        const std::optional<std::vector<u8>> bytes = provider->ReadFile(inside);
        if (!bytes || bytes->empty())
            return std::nullopt;
        Result<Document> converted = MdxConverter().importFromBytes(std::span<const u8>(bytes->data(), bytes->size()));
        return converted.ok() ? std::optional<Document>(std::move(*converted)) : std::nullopt;
    }
    if (path.size() > 4 && path.substr(path.size() - 4) == ".wem")
        return Parser().parse(path);
    mdx::Parser parser;
    Result<Document> converted = MdxConverter().fromMdx(parser.parse(path));
    return converted.ok() ? std::optional<Document>(std::move(*converted)) : std::nullopt;
}

u64 HashFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    u64 hash = 1469598103934665603ull;
    for (const char c : bytes) {
        hash ^= static_cast<u8>(c);
        hash *= 1099511628211ull;
    }
    return bytes.empty() ? 0 : hash;
}

/// @p document written as StarCraft II's `.m3`, hashed.
u64 M3Hash(const Document& document, const fs::path& scratch) {
    flakes::StagePhysics host;
    const StageHooks hooks = host.Hooks();
    flakes::io::M3ExportOptions options;
    options.stageHooks = &hooks;
    const flakes::io::M3ExportResult result = flakes::io::ConvertWemToM3(document, options);
    if (!result.ok())
        return 0;
    const fs::path file = scratch / "g0.m3";
    ::whiteout::m3::Writer().write(file.string(), *result.model);
    return HashFile(file);
}

/// @p document written as Warcraft III's `.mdx`, its stages baked by the host.
u64 MdxHash(const Document& document, const fs::path& scratch) {
    flakes::StagePhysics host;
    const StageHooks hooks = host.Hooks();
    flakes::io::MdxExportOptions options;
    options.profile = document.defaultProfile == ProfileId::Wc3Classic ? ProfileId::Wc3Classic
                                                                       : ProfileId::Wc3Reforged;
    options.stageHooks = &hooks;
    const flakes::io::MdxExportResult result = flakes::io::ConvertWemToMdx(document, options);
    if (!result.ok())
        return 0;
    const fs::path file = scratch / "g0.mdx";
    ::whiteout::mdx::Writer().write(file.string(), *result.model);
    return HashFile(file);
}

std::string Hex(u64 value) {
    char text[24];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(value));
    return text;
}

} // namespace

TEST_CASE("G-B0 what the census figures export", "[.bake-g0]") {
    // RAGDOLL_LIST: the census's figures. WDX_BAKE_G0_RECORD writes the hashes
    // to a file; WDX_BAKE_G0_GOLDEN compares against one.
    const char* list = std::getenv("RAGDOLL_LIST");
    REQUIRE(list != nullptr);
    const char* record = std::getenv("WDX_BAKE_G0_RECORD");
    const char* golden = std::getenv("WDX_BAKE_G0_GOLDEN");
    std::map<std::string, std::string> recorded;
    if (golden != nullptr) {
        std::ifstream in(golden);
        std::string key, hash;
        while (in >> key >> hash)
            recorded[key] = hash;
        REQUIRE_FALSE(recorded.empty());
    }
    const fs::path scratch = fs::temp_directory_path() / "physics_bake_g0";
    fs::create_directories(scratch);
    std::ifstream in(list);
    std::string path;
    std::optional<flakes::io::FileContentProvider> provider;
    std::vector<std::pair<std::string, std::string>> rows;
    u32 differ = 0;
    while (std::getline(in, path)) {
        if (path.empty())
            continue;
        std::optional<Document> read = ReadFigure(path, provider);
        if (!read || read->models.empty())
            continue;
        Document document = std::move(*read);
        Model& model = document.models[0];
        if (std::all_of(model.nodes.nodes.begin(), model.nodes.nodes.end(),
                        [](const Node& node) { return node.rig.role == RigRole::None; }))
            DetectRig(model);
        if (flakes::edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty())
            continue;
        std::string name = path;
        for (char& c : name)
            if (c == '/' || c == '\\' || c == ':' || c == ' ')
                c = '_';
        const auto keep = [&](const char* arm, u64 hash) {
            const std::string key = name + "|" + arm;
            rows.emplace_back(key, Hex(hash));
            if (golden != nullptr && recorded[key] != Hex(hash)) {
                ++differ;
                std::printf("DIFFERS %s\n", key.c_str());
            }
        };
        // As built: an On death ragdoll.
        keep("m3.ondeath", M3Hash(document, scratch));
        // The same ragdoll running from creation, and a partial one.
        Document always = document;
        always.models[0].physics.rigs.front().start = RigStart::Always;
        keep("m3.always", M3Hash(always, scratch));
        Document partial = always;
        PhysicsSet& set = partial.models[0].physics;
        for (std::size_t k = 1; k < set.rigs.front().bodies.size(); k += 2)
            if (PhysicsBody* body = set.body(set.rigs.front().bodies[k]))
                body->motion = BodyMotion::Kinematic;
        keep("m3.partial", M3Hash(partial, scratch));
        // Baked by the host for a game without physics, through a stage.
        Document staged = document;
        Model& owner = staged.models[0];
        PoseStage stage;
        stage.id = 1;
        stage.name = "ragdoll";
        stage.kind = StageKind::Ragdoll;
        stage.rig = owner.physics.rigs.front().id;
        stage.gravity = DefaultGravity(GameOf(staged.defaultProfile));
        for (const u32 id : owner.physics.rigs.front().bodies)
            if (const PhysicsBody* body = owner.physics.body(id))
                stage.driven.push_back(body->node);
        owner.poseStages.push_back(stage);
        keep("mdx.stage", MdxHash(staged, scratch));
        std::printf("%s\n", name.c_str());
    }
    if (record != nullptr) {
        std::ofstream out(record);
        for (const auto& [key, hash] : rows)
            out << key << ' ' << hash << '\n';
    }
    std::printf("figures %zu, arms differing %u\n", rows.size() / 4, differ);
    CHECK(differ == 0u);
}

// ---- The bake on the host's physics (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §14) -------

namespace {

using namespace physics_fixture;

BakeRun RunOn(const Document& document, u32 clip) {
    flakes::StagePhysics host;
    const BakeHooks hooks = host.BakeHooks();
    return SimulateClip(document, clip, hooks);
}

/// @p clip's keys at @p seconds, composed.
Pose KeyedPose(const Document& document, u32 clip, f32 seconds) {
    Mix mix;
    mix.plays.push_back(Play{clip, seconds, 1.0f, false});
    Pose pose;
    Animator(document, 0).evaluate(mix, pose);
    return pose;
}

/// @p run's recorded @p step of its own clip, composed.
Pose RecordedAt(const Document& document, const BakeRun& run, u32 step) {
    Pose pose = KeyedPose(document, run.clip, std::clamp(run.times[step], 0.0f, document.clips[run.clip].duration));
    RecordedPose(document, run, step, pose);
    return pose;
}

f32 TurnDegrees(const Quaternion& a, const Quaternion& b) {
    const Quaternion d = a.normalized().conjugate() * b.normalized();
    return 2.0f * std::atan2(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), std::abs(d.w)) * 57.2957795f;
}

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Vector3f Through(const Matrix44f& m, const Vector3f& p) {
    return Vector3f{p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
                    p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
                    p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

f32 SegmentDistance(const Vector3f& p, const Vector3f& a, const Vector3f& b) {
    const Vector3f ab = b - a;
    const f32 t = std::clamp((p - a).dot(ab) / std::max(ab.dot(ab), 1e-9f), 0.0f, 1.0f);
    return (p - (a + ab * t)).length();
}

} // namespace

TEST_CASE("G-B1 the host's run and bake are the same twice", "[physics][bake]") {
    Warrior warrior = MakeWarrior();
    const BakeRun a = RunOn(warrior.document, kStand);
    const BakeRun b = RunOn(warrior.document, kStand);
    REQUIRE(a.complete);
    REQUIRE(a.locals.size() == b.locals.size());
    CHECK(std::memcmp(a.locals.data(), b.locals.data(), a.locals.size() * sizeof(Transform)) == 0);
    Document one = warrior.document, two = warrior.document;
    REQUIRE(BakeClip(one, a).ok);
    REQUIRE(BakeClip(two, b).ok);
    CHECK(ReflectBytes(one.clips[kStand]) == ReflectBytes(two.clips[kStand]));
}

TEST_CASE("G-B5 each accuracy stays within its error of a key every step", "[physics][bake]") {
    Warrior warrior = MakeWarrior();
    const BakeRun run = RunOn(warrior.document, kStand);
    REQUIRE(run.complete);
    Document every = warrior.document;
    every.clips[kStand].physics->tolerance = 0.0f;
    const BakeReport full = BakeClip(every, run);
    REQUIRE(full.ok);
    const f32 height = ModelHeight(warrior.model());
    u32 lastKeys = full.keys;
    for (const f32 share : {0.0002f, 0.001f, 0.005f}) {
        Document reduced = warrior.document;
        reduced.clips[kStand].physics->tolerance = share;
        const BakeReport report = BakeClip(reduced, run);
        REQUIRE(report.ok);
        INFO("share " << share);
        CHECK(report.keys < lastKeys);
        lastKeys = report.keys;
        CHECK(MeasureKeyError(every, reduced, 0, {kStand}).maxError <= share * height * 1.05f);
    }
}

TEST_CASE("S5 a minute of a body lying still bakes in moments", "[physics][bake]") {
    // Keyed every step and reduced as they stood, a minute of Decay cost the
    // reduction the square of its steps: Bake all never finished.
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    document.clips[kDecayFlesh].duration = 60.0f;
    const BakeRun run = RunOn(document, kDecayFlesh);
    REQUIRE(run.complete);
    const auto start = std::chrono::steady_clock::now();
    const BakeReport report = BakeClip(document, run);
    const f64 seconds = std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
    REQUIRE(report.ok);
    CHECK(seconds < 10.0);
    CHECK(report.nodes > 0);
    CHECK(report.keys < 40 * report.nodes);
    CHECK(report.maxError <= document.clips[kDecayFlesh].physics->tolerance * ModelHeight(warrior.model()));
}

TEST_CASE("G-B10 the warrior end to end", "[physics][bake][warrior]") {
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    const Document original = document;
    std::vector<u32> all;
    for (u32 c = 0; c < kWarriorClips; ++c)
        all.push_back(c);
    const std::vector<u32> order = BakeOrder(document, all);
    const auto before = [&](u32 a, u32 b) {
        return std::find(order.begin(), order.end(), a) < std::find(order.begin(), order.end(), b);
    };
    CHECK(before(kStand, kAttack));
    CHECK(before(kDeath, kDecayFlesh));
    CHECK(before(kDecayFlesh, kDecayBone));

    // Bake all.
    std::map<u32, BakeRun> runs;
    std::map<u32, BakeReport> reports;
    for (const u32 c : order) {
        runs[c] = RunOn(document, c);
        REQUIRE(runs[c].complete);
        reports[c] = BakeClip(document, runs[c]);
        INFO(document.clips[c].name);
        REQUIRE(reports[c].ok);
    }
    const Model& model = document.models[0];
    const PhysicsBody* chestBody = model.physics.firstBodyOn(kChest);
    REQUIRE(chestBody != nullptr);
    REQUIRE(chestBody->shapes.front().kind == PhysicsShapeKind::Capsule);

    // The chains swing in Stand, and the cape never enters the torso.
    f32 swing = 0.0f;
    const Quaternion first = KeyedPose(document, kStand, 0.0f).local[warrior.cape[1]].rotation;
    for (f32 t = 0.0f; t <= 1.0f; t += 0.05f)
        swing = std::max(swing, TurnDegrees(first, KeyedPose(document, kStand, t).local[warrior.cape[1]].rotation));
    CHECK(swing > 2.0f);
    const BakeRun& stand = runs[kStand];
    f32 deepest = 1e30f;
    const auto [endA, endB] = CapsuleEnds(chestBody->shapes.front());
    for (u32 step = stand.first; step < stand.recorded(); ++step) {
        const Pose pose = RecordedAt(document, stand, step);
        const Vector3f a = Through(pose.frame[kChest], endA), b = Through(pose.frame[kChest], endB);
        for (std::size_t k = 1; k < warrior.cape.size(); ++k)
            deepest = std::min(deepest, SegmentDistance(OriginOf(pose.frame[warrior.cape[k]]), a, b) -
                                            chestBody->shapes.front().radius);
    }
    CHECK(deepest > -0.5f);

    // Seams meet in the loops.
    CHECK(reports[kStand].seamAfter < 0.5f);
    CHECK(reports[kWalk].seamAfter < 0.5f);

    // Death animates until frame 18, then the body drops and is thrown.
    const f32 pelvisAt = TurnDegrees(KeyedPose(document, kDeath, 0.5f).local[kPelvis].rotation,
                                     KeyedPose(original, kDeath, 0.5f).local[kPelvis].rotation);
    CHECK(pelvisAt < 0.5f);
    const Pose dropped = KeyedPose(document, kDeath, 1.4f);
    const Pose animated = KeyedPose(original, kDeath, 1.4f);
    CHECK((OriginOf(dropped.frame[kPelvis]) - OriginOf(animated.frame[kPelvis])).length() > 3.0f);

    // The corpse stays down through both Decays: it never stands up again.
    const f32 lying = OriginOf(KeyedPose(document, kDeath, 1.5f).frame[kPelvis]).z;
    CHECK(lying < 40.0f);
    for (const u32 decay : {kDecayFlesh, kDecayBone}) {
        for (f32 t = 0.0f; t <= 2.0f; t += 0.1f) {
            INFO(document.clips[decay].name << " at " << t);
            CHECK(OriginOf(KeyedPose(document, decay, t).frame[kPelvis]).z < lying + 5.0f);
        }
    }

    // A baked Stand in Death's lead-in still runs from its source: the lead-in
    // is Stand's own run, step for step.
    const BakeRun& death = runs[kDeath];
    REQUIRE(death.first >= 60u);
    const std::size_t lead = 60 * stand.nodes.size();
    REQUIRE(death.nodes == stand.nodes);
    CHECK(std::memcmp(death.locals.data(), stand.locals.data(), lead * sizeof(Transform)) == 0);

    // Attack ends on Stand's baked frame 0.
    const Pose attackEnd = KeyedPose(document, kAttack, 0.8f);
    const Pose standStart = KeyedPose(document, kStand, 0.0f);
    for (const u32 node : warrior.cape)
        CHECK(TurnDegrees(attackEnd.local[node].rotation, standStart.local[node].rotation) < 1.0f);

    // Unbaked in turn, every clip is its source again, to the byte.
    for (auto it = order.rbegin(); it != order.rend(); ++it)
        UnbakeClip(document, *it);
    for (u32 c = 0; c < kWarriorClips; ++c) {
        INFO(document.clips[c].name);
        CHECK(ReflectBytes(document.clips[c].containers) == ReflectBytes(original.clips[c].containers));
    }
    CHECK(ReflectBytes(document.models[0].animChannels) == ReflectBytes(original.models[0].animChannels));
}

TEST_CASE("S3 the strip reads the rule on the warrior", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    const Document& document = warrior.document;
    const PhysicsSet& physics = document.models[0].physics;
    const auto indexOf = [&](u32 id) {
        for (u32 b = 0; b < physics.bodies.size(); ++b)
            if (physics.bodies[b].id == id)
                return b;
        return kInvalidIndex;
    };
    const u32 figure = indexOf(physics.rigs.front().bodies.front());
    const u32 tail = physics.firstBodyOn(warrior.ponytail.front()) != nullptr
                         ? indexOf(physics.firstBodyOn(warrior.ponytail.front())->id)
                         : kInvalidIndex;
    REQUIRE(figure != kInvalidIndex);
    REQUIRE(tail != kInvalidIndex);
    const u32 end = ClipMs(document.clips[kDeath]);

    // Death: the drop keyed at 0.6 s, to the end, on a 16 ms sample.
    const edit::ClipSwitches death = edit::SampleSwitches(document, 0, kDeath);
    const std::vector<edit::SwitchSpan> drop = edit::RigSpans(death, 0);
    REQUIRE(drop.size() == 1);
    CHECK_FALSE(drop[0].derived);
    CHECK(drop[0].startMs >= 592);
    CHECK(drop[0].startMs <= 608);
    CHECK(drop[0].endMs >= end);
    // The figure follows until the drop, then is the rig's.
    const std::vector<edit::SwitchSpan> body = edit::BodySpans(death, figure);
    REQUIRE(body.size() == 1);
    CHECK(body[0].why == SwitchWhy::Dropped);
    CHECK_FALSE(body[0].derived);
    CHECK(body[0].startMs == drop[0].startMs);
    // A chain is Dynamic by its State the whole clip: a default, dashed.
    const std::vector<edit::SwitchSpan> chain = edit::BodySpans(death, tail);
    REQUIRE(chain.size() == 1);
    CHECK(chain[0].startMs == 0);
    CHECK(chain[0].derived);
    // Stand keys nothing: the figure never leaves its animation.
    CHECK(edit::BodySpans(edit::SampleSwitches(document, 0, kStand), figure).empty());

    // *Stays kinematic in a ragdoll* keeps it out of the drop, and says so.
    Warrior kept = MakeWarrior();
    kept.document.models[0].physics.bodies[figure].exemptFromRagdoll = true;
    const edit::ClipSwitches held = edit::SampleSwitches(kept.document, 0, kDeath);
    CHECK(edit::BodySpans(held, figure).empty());
    const std::vector<edit::SwitchSpan> exempt = edit::ExemptSpans(held, figure);
    REQUIRE(exempt.size() == 1);
    CHECK(exempt[0].startMs == drop[0].startMs);
    CHECK(std::string(edit::SwitchWhyKey(held.states[static_cast<std::size_t>(held.steps - 1) * held.bodies + figure])) ==
          "physics.sim.why.exempt");
}

TEST_CASE("S3 the strip's rows follow the folds and the hiding", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    using Kind = edit::SimulateRow::Kind;
    Warrior warrior = MakeWarrior();
    const Document& document = warrior.document;
    const PhysicsRig& rig = document.models[0].physics.rigs.front();
    const auto count = [](const std::vector<edit::SimulateRow>& rows, Kind kind) {
        return std::count_if(rows.begin(), rows.end(), [&](const edit::SimulateRow& r) { return r.kind == kind; });
    };
    edit::PhysicsViewOptions view;
    std::vector<edit::SimulateRow> rows = edit::SimulateRows(document, 0, kDeath, view);
    REQUIRE(rows.size() >= 2);
    CHECK(rows[0].kind == Kind::RigHeader);
    CHECK(rows[1].kind == Kind::Rig);
    CHECK(rows[1].record == rig.id);
    CHECK(count(rows, Kind::Member) == static_cast<std::ptrdiff_t>(rig.bodies.size()));
    CHECK(count(rows, Kind::Loose) == 0);
    // Death's blast is its one world force; Stand has none.
    CHECK(count(rows, Kind::World) == 1);
    CHECK(count(edit::SimulateRows(document, 0, kStand, view), Kind::World) == 0);
    // A hidden body loses its row; a folded rig, all of its members'.
    view.hidden = {rig.bodies.back()};
    CHECK(count(edit::SimulateRows(document, 0, kDeath, view), Kind::Member) ==
          static_cast<std::ptrdiff_t>(rig.bodies.size()) - 1);
    view.sim.folded = {rig.id};
    view.sim.worldFolded = true;
    rows = edit::SimulateRows(document, 0, kDeath, view);
    CHECK(count(rows, Kind::Member) == 0);
    CHECK(count(rows, Kind::World) == 0);
    CHECK(count(rows, Kind::WorldHeader) == 1);
}

TEST_CASE("S4 spans read back as written", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    const PhysicsSet& physics = document.models[0].physics;
    const edit::SwitchRow rig{edit::SwitchRow::Kind::Rig, warrior.rig};
    const edit::SwitchRow figure{edit::SwitchRow::Kind::Body, physics.rigs.front().bodies.front()};
    const u32 end = ClipMs(document.clips[kDeath]);

    // Death keys the drop at 0.6 s; the figure is unkeyed and follows.
    bool keyed = false;
    std::vector<edit::KeyedSpan> drop = edit::KeyedSpans(document, 0, kDeath, rig, &keyed);
    CHECK(keyed);
    REQUIRE(drop.size() == 1);
    CHECK(drop[0] == edit::KeyedSpan{600, end, end});
    CHECK(edit::KeyedSpans(document, 0, kDeath, figure, &keyed).empty());
    CHECK_FALSE(keyed);
    CHECK(edit::Keyable(document.models[0], figure));

    // Two spans, the second handed back, written and read.
    const std::vector<edit::KeyedSpan> two{{100, 300, 300}, {500, 900, 650}};
    edit::WriteSpans(document, 0, kDeath, figure, two);
    CHECK(edit::KeyedSpans(document, 0, kDeath, figure, &keyed) == two);
    CHECK(keyed);
    // Spans that touch merge; one past the end is cut to it.
    edit::WriteSpans(document, 0, kDeath, figure, {{100, 300, 300}, {300, 400, 400}, {1400, 9000, 9000}});
    CHECK(edit::KeyedSpans(document, 0, kDeath, figure) ==
          std::vector<edit::KeyedSpan>{{100, 400, 400}, {1400, end, end}});

    // The rule reads what was written: dynamic from 0.1 s, by its own key.
    const edit::ClipSwitches switches = edit::SampleSwitches(document, 0, kDeath);
    u32 index = 0;
    while (physics.bodies[index].id != figure.record)
        ++index;
    const std::vector<edit::SwitchSpan> read = edit::BodySpans(switches, index);
    REQUIRE_FALSE(read.empty());
    CHECK(read.front().why == SwitchWhy::Keyed);
    CHECK(read.front().startMs >= 100);
    CHECK(read.front().startMs <= 112);

    // The verbs.
    CHECK(edit::OnFrom({{100, 300, 300}}, 200, end) == std::vector<edit::KeyedSpan>{{100, end, end}});
    CHECK(edit::OffFrom({{100, end, end}}, 700, 250) == std::vector<edit::KeyedSpan>{{100, 700, 450}});
    CHECK(edit::OffFrom({{100, end, end}}, 200, 250) == std::vector<edit::KeyedSpan>{{100, 200, 100}});
    CHECK(edit::OffFrom({{500, end, end}}, 200, 250).empty());
    // A hand-back that starts within a step of the end before it: the Blend
    // keys stay in time order.
    const std::vector<edit::KeyedSpan> close{{1000, 1300, 1050}, {1310, 1400, 1310}};
    edit::WriteSpans(document, 0, kDeath, figure, close);
    const SubTrack* blend =
        FindSubTrack(document.clips[kDeath], FindPhysicsChannel(document.models[0], figure.record, Channel::PhysicsBlend));
    REQUIRE(blend != nullptr);
    CHECK(std::is_sorted(blend->times.begin(), blend->times.end()));
    CHECK(std::adjacent_find(blend->times.begin(), blend->times.end()) == blend->times.end());
    CHECK(edit::KeyedSpans(document, 0, kDeath, figure) == close);
    // Clearing puts the default back.
    edit::ClearSpans(document, 0, kDeath, figure);
    CHECK(edit::KeyedSpans(document, 0, kDeath, figure, &keyed).empty());
    CHECK_FALSE(keyed);
}

TEST_CASE("S4 G-B7 span edits undo and redo to the byte", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    const PhysicsSet& physics = document.models[0].physics;
    const u32 figure = physics.rigs.front().bodies.front();
    edit::PhysicsSelection picks;
    picks.Set({edit::PhysicsPick::Kind::Body, figure});
    const auto bytes = [&] {
        std::vector<u8> out = ReflectBytes(document.clips);
        const std::vector<u8> table = ReflectBytes(document.models[0].animChannels);
        out.insert(out.end(), table.begin(), table.end());
        return out;
    };
    const auto original = bytes();

    // K on the figure in Stand, then in Walk: the second clip reuses the
    // channel the first appended.
    const edit::AnimEdit stand = edit::SwitchPicks(document, 0, kStand, picks, 400, edit::SwitchVerb::Toggle);
    REQUIRE_FALSE(stand.empty());
    CHECK(stand.appended.size() == 1);
    const auto afterStand = bytes();
    const edit::AnimEdit walk = edit::SwitchPicks(document, 0, kWalk, picks, 250, edit::SwitchVerb::Toggle);
    REQUIRE_FALSE(walk.empty());
    CHECK(walk.appended.empty());
    const auto afterWalk = bytes();
    const u32 walkEnd = ClipMs(document.clips[kWalk]);
    CHECK(edit::KeyedSpans(document, 0, kWalk, {edit::SwitchRow::Kind::Body, figure}) ==
          std::vector<edit::KeyedSpan>{{250, walkEnd, walkEnd}});

    // K again at 0.7 s: Follows from there, handed back over 0.25 s.
    const edit::AnimEdit off = edit::SwitchPicks(document, 0, kStand, picks, 700, edit::SwitchVerb::Toggle);
    CHECK(edit::KeyedSpans(document, 0, kStand, {edit::SwitchRow::Kind::Body, figure}) ==
          std::vector<edit::KeyedSpan>{{400, 700, 450}});
    const auto afterOff = bytes();

    // Delete the span.
    const std::vector<edit::SpanPick> spans{{edit::SpanPick::Row::Body, figure, 400}};
    const edit::AnimEdit gone = edit::DeleteSpans(document, 0, kStand, spans);
    CHECK(edit::KeyedSpans(document, 0, kStand, {edit::SwitchRow::Kind::Body, figure}).empty());

    // A wind in Death's bake beside its blast, and the blast deleted.
    const edit::AnimEdit wind = edit::SpanEdit(document, 0, {kDeath}, [&] {
        edit::AddWorldForce(document, kDeath, BakeWorldForce::Kind::Wind, 200);
    });
    REQUIRE(document.clips[kDeath].physics->world.size() == 2);
    CHECK(document.clips[kDeath].physics->world[1].channels == (1u << 16));
    const auto afterWind = bytes();
    const std::vector<edit::SpanPick> blast{{edit::SpanPick::Row::World, 0, 600}};
    const edit::AnimEdit unblast = edit::DeleteSpans(document, 0, kDeath, blast);
    REQUIRE(document.clips[kDeath].physics->world.size() == 1);
    CHECK(document.clips[kDeath].physics->world[0].kind == BakeWorldForce::Kind::Wind);

    // All the way back, and all the way forward again.
    for (const edit::AnimEdit* step : {&unblast, &wind, &gone, &off, &walk, &stand})
        edit::Undo(document, *step, 0);
    CHECK((bytes() == original));
    edit::Redo(document, stand, 0);
    CHECK((bytes() == afterStand));
    edit::Redo(document, walk, 0);
    CHECK((bytes() == afterWalk));
    edit::Redo(document, off, 0);
    CHECK((bytes() == afterOff));
    edit::Redo(document, gone, 0);
    edit::Redo(document, wind, 0);
    CHECK((bytes() == afterWind));
    edit::Redo(document, unblast, 0);
    CHECK(document.clips[kDeath].physics->world.size() == 1);
}

TEST_CASE("S4 a field's spans read back as written", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    Model& model = document.models[0];
    Node node;
    node.name = "Push";
    node.kind = NodeKind::ForceField;
    ForceFieldPayload field;
    field.strength = 2.0f;
    node.payload = field;
    const u32 at = model.nodes.add(node);
    const u32 end = ClipMs(document.clips[kDeath]);

    bool keyed = true;
    CHECK(edit::KeyedFieldSpans(document, 0, kDeath, at, &keyed) == std::vector<edit::FieldSpan>{{0, end, 0, 0}});
    CHECK_FALSE(keyed);
    // Off from 0.5 s, a frame down to 0; on again from 1.0 s, a frame up.
    std::vector<edit::FieldSpan> spans = edit::FieldOffFrom({{0, end, 0, 0}}, 500);
    spans = edit::FieldOnFrom(spans, 1000, end);
    edit::WriteFieldSpans(document, 0, kDeath, at, spans);
    const std::vector<edit::FieldSpan> read = edit::KeyedFieldSpans(document, 0, kDeath, at, &keyed);
    CHECK(keyed);
    CHECK(read == spans);
    // What the strip draws agrees: off between.
    std::vector<std::pair<f32, f32>> curve;
    const std::vector<edit::SwitchSpan> drawn = edit::FieldSpans(document, 0, kDeath, at, &curve);
    REQUIRE(drawn.size() == 2);
    CHECK(drawn[0].startMs == 0);
    CHECK(drawn[0].endMs <= 512);
    CHECK(drawn[1].startMs >= 976);
    // A pulse is a blast's length.
    const std::vector<edit::FieldSpan> pulse = edit::FieldPulse({}, 300, end);
    REQUIRE(pulse.size() == 1);
    CHECK(pulse[0].endMs - pulse[0].startMs == 100);
    // A ramp at the clip's own ends is kept too.
    const std::vector<edit::FieldSpan> edges{{0, end, 10, 40}};
    edit::WriteFieldSpans(document, 0, kDeath, at, edges);
    CHECK(edit::KeyedFieldSpans(document, 0, kDeath, at) == edges);
}

TEST_CASE("S4 G-B7 a switch in every animation or the chosen ones is one step", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    Model& model = document.models[0];
    const edit::SwitchRow figure{edit::SwitchRow::Kind::Body, model.physics.rigs.front().bodies.front()};
    const edit::SwitchRow ponytail{edit::SwitchRow::Kind::Body, model.physics.firstBodyOn(warrior.ponytail.front())->id};
    Node node;
    node.name = "Push";
    node.kind = NodeKind::ForceField;
    ForceFieldPayload field;
    field.strength = 2.0f;
    node.payload = field;
    const u32 push = model.nodes.add(node);
    const auto bytes = [&] {
        std::vector<u8> out = ReflectBytes(document.clips);
        const std::vector<u8> table = ReflectBytes(document.models[0].animChannels);
        out.insert(out.end(), table.begin(), table.end());
        return out;
    };
    const auto original = bytes();

    // Unkeyed, each plays its default through every clip.
    for (u32 c = 0; c < kWarriorClips; ++c) {
        CHECK(edit::WholeClipOf(document, 0, c, figure) == edit::WholeClip::Off);
        CHECK(edit::WholeClipOf(document, 0, c, ponytail) == edit::WholeClip::On);
        CHECK(edit::FieldWholeClipOf(document, 0, c, push) == edit::WholeClip::On);
    }

    // Dynamic in every animation keys the figure alone: the ponytail already is.
    std::vector<edit::ClipSwitch> every;
    for (u32 c = 0; c < kWarriorClips; ++c)
        every.push_back({c, true});
    const std::vector<edit::SwitchRow> both{figure, ponytail};
    const edit::AnimEdit dynamic = edit::SwitchWholeClips(document, 0, every, both, {});
    REQUIRE_FALSE(dynamic.empty());
    for (u32 c = 0; c < kWarriorClips; ++c) {
        CHECK(edit::WholeClipOf(document, 0, c, figure) == edit::WholeClip::On);
        bool keyed = true;
        edit::KeyedSpans(document, 0, c, ponytail, &keyed);
        CHECK_FALSE(keyed);
    }
    const auto afterDynamic = bytes();
    CHECK(edit::SwitchWholeClips(document, 0, every, both, {}).empty());

    // The chooser's: the field off in Stand and Walk, the rest left as they play.
    const std::vector<edit::ClipSwitch> chosen{{kStand, false}, {kWalk, false}};
    const std::vector<u32> fields{push};
    const edit::AnimEdit off = edit::SwitchWholeClips(document, 0, chosen, {}, fields);
    REQUIRE_FALSE(off.empty());
    CHECK(edit::FieldWholeClipOf(document, 0, kStand, push) == edit::WholeClip::Off);
    CHECK(edit::FieldWholeClipOf(document, 0, kWalk, push) == edit::WholeClip::Off);
    bool keyed = true;
    CHECK(edit::FieldWholeClipOf(document, 0, kAttack, push) == edit::WholeClip::On);
    edit::KeyedFieldSpans(document, 0, kAttack, push, &keyed);
    CHECK_FALSE(keyed);
    const auto afterOff = bytes();

    // Clearing a clip's Strength keys puts the rest strength back.
    const edit::AnimEdit cleared =
        edit::SpanEdit(document, 0, {kStand}, [&] { edit::ClearFieldSpans(document, 0, kStand, push); });
    CHECK(edit::FieldWholeClipOf(document, 0, kStand, push) == edit::WholeClip::On);
    edit::KeyedFieldSpans(document, 0, kStand, push, &keyed);
    CHECK_FALSE(keyed);

    // A stretch of a clip reads as part of it.
    Document part = document;
    const u32 end = ClipMs(part.clips[kWalk]);
    edit::WriteSpans(part, 0, kWalk, figure, {{100, 300, 300}});
    CHECK(edit::WholeClipOf(part, 0, kWalk, figure) == edit::WholeClip::Part);
    edit::WriteFieldSpans(part, 0, kWalk, push, edit::FieldOnFrom({}, 500, end));
    CHECK(edit::FieldWholeClipOf(part, 0, kWalk, push) == edit::WholeClip::Part);

    // Each is one step back, to the byte.
    edit::Undo(document, cleared, 0);
    CHECK((bytes() == afterOff));
    edit::Undo(document, off, 0);
    CHECK((bytes() == afterDynamic));
    edit::Undo(document, dynamic, 0);
    CHECK((bytes() == original));
    edit::Redo(document, dynamic, 0);
    CHECK((bytes() == afterDynamic));
    edit::Redo(document, off, 0);
    CHECK((bytes() == afterOff));
}

namespace {

/// The worker's outcome once it is done: the host's per-frame poll, in a loop.
whiteout::flakes::edit::BakeWorker::Outcome Finish(whiteout::flakes::edit::BakeWorker& worker, Document& document) {
    for (;;) {
        whiteout::flakes::edit::BakeWorker::Outcome outcome = worker.Poll(document);
        if (outcome.done || !worker.Running())
            return outcome;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

std::vector<u8> ClipsAndChannels(const Document& document) {
    std::vector<u8> out = ReflectBytes(document.clips);
    const std::vector<u8> table = ReflectBytes(document.models[0].animChannels);
    out.insert(out.end(), table.begin(), table.end());
    return out;
}

} // namespace

TEST_CASE("S5 G-B7 a bake and bake all undo and redo to the byte", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    const auto original = ClipsAndChannels(document);

    // Bake Stand on the worker; applied as one entry.
    edit::BakeWorker worker;
    worker.Start(document, 0, {kStand}, 1, nullptr);
    edit::BakeWorker::Outcome outcome = Finish(worker, document);
    REQUIRE(outcome.done);
    INFO(outcome.error);
    REQUIRE(outcome.refused == nullptr);
    REQUIRE_FALSE(outcome.edit.empty());
    REQUIRE(outcome.reports.size() == 1);
    CHECK(outcome.reports[0].ok);
    REQUIRE(document.clips[kStand].physics->baked.has_value());
    const auto baked = ClipsAndChannels(document);
    edit::Undo(document, outcome.edit, 0);
    CHECK((ClipsAndChannels(document) == original));
    edit::Redo(document, outcome.edit, 0);
    CHECK((ClipsAndChannels(document) == baked));

    // A duplicate keeps the record and unbakes on its own to Stand's source.
    const edit::ClipAddEdit copy = edit::DuplicateClip(document, 0, kStand, "Stand Copy");
    REQUIRE_FALSE(copy.empty());
    const u32 copied = static_cast<u32>(document.clips.size() - 1);
    REQUIRE(document.clips[copied].physics->baked.has_value());
    UnbakeClip(document, copied, false);
    CHECK((ReflectBytes(document.clips[copied].containers) == ReflectBytes(Warrior(MakeWarrior()).document.clips[kStand].containers)));
    edit::Undo(document, copy, 0);
    REQUIRE(document.clips.size() == kWarriorClips);

    // Unbake: one entry, back to the source.
    const edit::AnimEdit unbake = edit::UnbakeEdit(document, 0, kStand);
    REQUIRE_FALSE(unbake.empty());
    CHECK_FALSE(document.clips[kStand].physics->baked.has_value());
    CHECK((ReflectBytes(document.clips[kStand].containers) == ReflectBytes(MakeWarrior().document.clips[kStand].containers)));
    edit::Undo(document, unbake, 0);
    CHECK((ClipsAndChannels(document) == baked));
    edit::Undo(document, outcome.edit, 0);
    CHECK((ClipsAndChannels(document) == original));

    // Bake all set up: every clip, one entry.
    const std::vector<u32> setUp = edit::SetUpClips(document, 0);
    CHECK(setUp.size() == kWarriorClips);
    worker.Start(document, 0, setUp, 1, nullptr);
    const edit::BakeWorker::Outcome all = Finish(worker, document);
    INFO(all.error);
    REQUIRE(all.refused == nullptr);
    CHECK(all.reports.size() == kWarriorClips);
    for (u32 c = 0; c < kWarriorClips; ++c)
        CHECK(document.clips[c].physics->baked.has_value());
    const auto bakedAll = ClipsAndChannels(document);
    edit::Undo(document, all.edit, 0);
    CHECK((ClipsAndChannels(document) == original));
    edit::Redo(document, all.edit, 0);
    CHECK((ClipsAndChannels(document) == bakedAll));
}

TEST_CASE("S5 a bake is refused when what it read changed meanwhile", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    edit::BakeWorker worker;
    worker.Start(document, 0, {kWalk}, 1, nullptr);
    // A setting changed while it runs: the inputs no longer hold.
    ClipPhysics settings = *document.clips[kWalk].physics;
    settings.preheat = 4;
    const edit::AnimEdit changed = edit::SetClipPhysics(document, 0, kWalk, settings);
    REQUIRE_FALSE(changed.empty());
    const auto before = ClipsAndChannels(document);
    const edit::BakeWorker::Outcome outcome = Finish(worker, document);
    REQUIRE(outcome.done);
    REQUIRE(outcome.refused != nullptr);
    CHECK(std::string(outcome.refused) == "physics.bake.refused.changed");
    CHECK(outcome.edit.empty());
    CHECK((ClipsAndChannels(document) == before));
}

TEST_CASE("S4 a blast's node follows a node the Nodes workspace removes", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    const u32 centre = warrior.cape.back();
    REQUIRE(warrior.ponytail.back() < centre);
    document.clips[kDeath].physics->world[0].centreNode = centre;
    const edit::NodeRemoveEdit removed = edit::RemoveNodes(document, 0, {warrior.ponytail.back()});
    REQUIRE_FALSE(removed.removed.empty());
    CHECK(document.clips[kDeath].physics->world[0].centreNode == centre - 1);
    edit::Undo(document, removed, 0);
    CHECK(document.clips[kDeath].physics->world[0].centreNode == centre);
    edit::Redo(document, removed, 0);
    CHECK(document.clips[kDeath].physics->world[0].centreNode == centre - 1);
}

TEST_CASE("S5 G-B7 a Rebake undoes to the byte with a channel declared since", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    edit::BakeWorker worker;
    worker.Start(document, 0, {kStand}, 1, nullptr);
    REQUIRE(Finish(worker, document).refused == nullptr);
    REQUIRE_FALSE(document.clips[kStand].physics->baked->appended.empty());
    // A channel declared after the bake's, as a switch keyed elsewhere is.
    AnimChannel later;
    later.id = document.models[0].animChannels.nextFreeId();
    later.target.kind = TrackTarget::Kind::Node;
    later.target.node = 0;
    later.target.channel = Channel::Scale;
    later.valueType = geom::AttrType::F32x3;
    document.models[0].animChannels.add(later);
    const auto before = ClipsAndChannels(document);
    worker.Start(document, 0, {kStand}, 1, nullptr);
    const edit::BakeWorker::Outcome rebake = Finish(worker, document);
    INFO(rebake.error);
    REQUIRE(rebake.refused == nullptr);
    const auto after = ClipsAndChannels(document);
    edit::Undo(document, rebake.edit, 0);
    CHECK((ClipsAndChannels(document) == before));
    edit::Redo(document, rebake.edit, 0);
    CHECK((ClipsAndChannels(document) == after));
}

TEST_CASE("S5 G-B7 settings edits and the rename that follows them", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    const auto original = ClipsAndChannels(document);

    // One setting, one entry; the record and the world kept.
    ClipPhysics settings = *document.clips[kDeath].physics;
    settings.tolerance = 0.005f;
    settings.stepRate = 120;
    const edit::AnimEdit set = edit::SetClipPhysics(document, 0, kDeath, settings);
    REQUIRE_FALSE(set.empty());
    CHECK(document.clips[kDeath].physics->tolerance == 0.005f);
    CHECK(document.clips[kDeath].physics->world.size() == 1);
    // Applied to Stand and Walk: their accuracy and rate, not their travel.
    const std::vector<u32> to{kStand, kWalk};
    const edit::AnimEdit applied = edit::ApplyClipPhysics(document, 0, kDeath, to);
    REQUIRE_FALSE(applied.empty());
    CHECK(document.clips[kStand].physics->tolerance == 0.005f);
    CHECK(document.clips[kWalk].physics->stepRate == 120);
    CHECK(document.clips[kWalk].physics->travel);
    CHECK(document.clips[kStand].physics->world.empty());

    // Attack goes to Stand by name; renaming Stand carries the name.
    ClipPhysics attack = *document.clips[kAttack].physics;
    attack.goesTo = BakeTo::Clip;
    attack.goesToClip = "Stand";
    const edit::AnimEdit named = edit::SetClipPhysics(document, 0, kAttack, attack);
    const edit::AnimEdit renamed = edit::SetClipName(document, 0, kStand, "Stand - 2");
    REQUIRE_FALSE(renamed.empty());
    CHECK(document.clips[kStand].name == "Stand - 2");
    CHECK(document.clips[kAttack].physics->goesToClip == "Stand - 2");
    edit::Undo(document, renamed, 0);
    CHECK(document.clips[kStand].name == "Stand");
    CHECK(document.clips[kAttack].physics->goesToClip == "Stand");

    for (const edit::AnimEdit* step : {&named, &applied, &set})
        edit::Undo(document, *step, 0);
    CHECK((ClipsAndChannels(document) == original));
}

TEST_CASE("S5 the first edit in Simulate sets a clip up", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    document.clips[kStand].physics.reset();
    CHECK(edit::SetUpClips(document, 0).size() == kWarriorClips - 1);
    edit::PhysicsSelection picks;
    picks.Set({edit::PhysicsPick::Kind::Rig, warrior.rig});
    const edit::AnimEdit keyed = edit::SwitchPicks(document, 0, kStand, picks, 300, edit::SwitchVerb::On);
    REQUIRE_FALSE(keyed.empty());
    CHECK(document.clips[kStand].physics.has_value());
    edit::Undo(document, keyed, 0);
    CHECK_FALSE(document.clips[kStand].physics.has_value());
}

TEST_CASE("S5 a bake leaves no clip out of date and closes a once-played seam", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    // Stand still on the window it was imported with, which the bake
    // detaches, and not set up, which the bake does to hold its record.
    document.clips[kStand].native.set("intervalStart", 0);
    document.clips[kStand].native.set("intervalEnd", 1000);
    document.clips[kStand].physics.reset();
    REQUIRE(OnImportedTimeline(document.clips[kStand]));
    std::vector<u32> clips = edit::SetUpClips(document, 0);
    clips.push_back(kStand);
    edit::BakeWorker worker;
    worker.Start(document, 0, clips, 1, nullptr);
    const edit::BakeWorker::Outcome all = Finish(worker, document);
    INFO(all.error);
    REQUIRE(all.refused == nullptr);
    CHECK_FALSE(OnImportedTimeline(document.clips[kStand]));
    // Every record still holds against the document as the bake left it.
    for (u32 c = 0; c < kWarriorClips; ++c) {
        INFO(document.clips[c].name);
        REQUIRE(document.clips[c].physics->baked.has_value());
        CHECK(document.clips[c].physics->baked->inputs == BakeInputs(document, c));
    }
    // Attack goes to Stand: its end meets Stand's frame there.
    const PhysicsBake& attack = *document.clips[kAttack].physics->baked;
    CHECK(attack.seamAfter <= attack.seamBefore + 1e-3f);
    CHECK(attack.seamAfter < 2.0f);
    // Death goes nowhere: it has no seam.
    CHECK(document.clips[kDeath].physics->baked->seamAfter == 0.0f);
}

// ---- S6: the exports (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §8.6, G-B6) ----------------

namespace {

/// @p document written as `.mdx`, its set-up clips' physics baked when asked.
u64 MdxHashWith(const Document& document, bool bakePhysics, std::vector<std::shared_ptr<const BakeRun>> runs = {}) {
    const fs::path scratch = fs::temp_directory_path() / "physics_bake_g6";
    fs::create_directories(scratch);
    flakes::StagePhysics host;
    const StageHooks hooks = host.Hooks();
    flakes::StagePhysics clips;
    const BakeHooks bake = clips.BakeHooks();
    flakes::io::MdxExportOptions options;
    options.profile = ProfileId::Wc3Reforged;
    options.stageHooks = &hooks;
    options.bakePhysics = bakePhysics;
    options.bakeHooks = &bake;
    options.bakeRuns = std::move(runs);
    const flakes::io::MdxExportResult result = flakes::io::ConvertWemToMdx(document, options);
    if (!result.ok())
        return 0;
    const fs::path file = scratch / "g6.mdx";
    ::whiteout::mdx::Writer().write(file.string(), *result.model);
    return HashFile(file);
}

/// @p step (a Step track's keys) at @p seconds: the last key at or before it,
/// the first before any.
f32 StepAt(const SubTrack& track, f32 seconds) {
    f32 value = 0.0f;
    for (std::size_t k = 0; k < track.times.size() && (k + 1) * sizeof(f32) <= track.values.size(); ++k) {
        if (k > 0 && track.times[k] > seconds + 1e-6f)
            break;
        std::memcpy(&value, track.values.data() + k * sizeof(f32), sizeof value);
    }
    return value;
}

/// Each body's state at @p seconds of @p clip as StarCraft II's switch pass
/// reads the staged `.m3` document: its `dynamicState` where keyed, else its
/// constant; an inheriting body its nearest bodied ancestor's current state
/// (`Sc2PhysicsStage::UpdateDrivenState`).
std::vector<u8> Sc2Reads(const Document& staged, u32 clip, f32 seconds, const std::vector<u8>& previous) {
    const Model& model = staged.models[0];
    const PhysicsSet& physics = model.physics;
    std::vector<u8> out(physics.bodies.size(), 0);
    for (std::size_t b = 0; b < physics.bodies.size(); ++b) {
        const PhysicsBody& body = physics.bodies[b];
        if (body.motion == BodyMotion::Static)
            continue;
        if (body.inheritDynamic) {
            u32 node = body.node < model.nodes.size() ? model.nodes.nodes[body.node].parent : kInvalidNode;
            while (node < model.nodes.size() && physics.firstBodyOn(node) == nullptr)
                node = model.nodes.nodes[node].parent;
            const PhysicsBody* above = node < model.nodes.size() ? physics.firstBodyOn(node) : nullptr;
            const std::size_t at = above != nullptr ? static_cast<std::size_t>(above - physics.bodies.data()) : b;
            out[b] = above == nullptr ? 0 : at < b ? out[at] : (at < previous.size() ? previous[at] : 0);
            continue;
        }
        const u32 channel = FindPhysicsChannel(model, body.id, Channel::PhysicsDynamic);
        const SubTrack* track = channel != kInvalidIndex ? FindSubTrack(staged.clips[clip], channel) : nullptr;
        out[b] = track != nullptr && !track->times.empty() ? (StepAt(*track, seconds) >= 0.5f ? 1 : 0)
                                                            : (body.simulates ? 1 : 0);
    }
    return out;
}

/// @p document staged for StarCraft II as `ConvertWemToM3` stages it.
Document StagedForSc2(const Document& document, bool bakedKeys) {
    flakes::StagePhysics host;
    const StageHooks hooks = host.Hooks();
    flakes::io::WemStagingOptions staging;
    staging.bakedKeys = bakedKeys;
    Document scratch;
    const flakes::io::WemStagingResult staged =
        flakes::io::PrepareWemExport(document, ProfileId::Sc2, scratch, staging, &hooks);
    REQUIRE(staged.ok());
    return staged.document == &scratch ? std::move(scratch) : *staged.document;
}

/// Every kept body's state, at every 60 Hz step of every clip, as the game
/// reads @p staged against the rule on @p source; returns how many differ.
u32 Sc2Disagreements(const Document& source, const Document& staged) {
    u32 differ = 0;
    const PhysicsSet& kept = staged.models[0].physics;
    for (u32 c = 0; c < source.clips.size(); ++c) {
        const SwitchReader rule(source, 0, c, SwitchScope::Clip);
        std::vector<BodySwitch> previous, now;
        std::vector<u8> read;
        const u32 steps = static_cast<u32>(std::ceil(source.clips[c].duration * 60.0f));
        for (u32 k = 0; k <= steps; ++k) {
            const f32 t = std::min(static_cast<f32>(k) / 60.0f, source.clips[c].duration);
            rule.read(t, previous, now);
            read = Sc2Reads(staged, c, t, read);
            for (std::size_t b = 0; b < kept.bodies.size(); ++b) {
                const PhysicsBody* was = source.models[0].physics.body(kept.bodies[b].id);
                if (was == nullptr)
                    continue;
                const std::size_t at = static_cast<std::size_t>(was - source.models[0].physics.bodies.data());
                if ((now[at].active ? 1 : 0) != read[b]) {
                    ++differ;
                    UNSCOPED_INFO(source.clips[c].name << " at " << t << ": body " << kept.bodies[b].id << " rule "
                                                      << now[at].active << " game " << int(read[b]));
                }
            }
            previous = now;
        }
    }
    return differ;
}

} // namespace

TEST_CASE("S6 G-B6 an MDX export bakes set-up clips only when asked and as the Bake button does",
          "[physics][bake][export]") {
    Warrior warrior = MakeWarrior();
    const Document& document = warrior.document;
    // Off: the animation alone, as with no settings at all.
    Document bare = document;
    for (Clip& clip : bare.clips)
        clip.physics.reset();
    const u64 off = MdxHashWith(document, false);
    REQUIRE(off != 0);
    CHECK(off == MdxHashWith(bare, false));
    // On: byte for byte what Bake all writes, run afresh or from the editor's runs.
    Document baked = document;
    flakes::StagePhysics host;
    const BakeHooks hooks = host.BakeHooks();
    std::vector<std::shared_ptr<const BakeRun>> runs;
    for (const u32 clip : BakeOrder(baked, UnbakedSetUpClips(baked))) {
        auto run = std::make_shared<BakeRun>(SimulateClip(baked, clip, hooks));
        REQUIRE(run->complete);
        REQUIRE(BakeClip(baked, *run).ok);
        runs.push_back(run);
    }
    const u64 button = MdxHashWith(baked, false);
    CHECK(button != off);
    CHECK(MdxHashWith(document, true) == button);
    // The editor's runs are Bake all's own only for the first clip, whose
    // inputs a later bake does not touch; the rest run again, to the same keys.
    CHECK(MdxHashWith(document, true, runs) == button);
}

TEST_CASE("an MDX export bakes every clip a rig running from creation moves in, set up or not",
          "[physics][bake][export]") {
    // A World of Warcraft model's rig: Always, its chains Dynamic, no clip set up.
    Warrior warrior = MakeWarrior();
    Document bare = warrior.document;
    for (Clip& clip : bare.clips)
        clip.physics.reset();
    CHECK(UnbakedSetUpClips(bare).empty());
    CHECK(UnbakedPhysicsClips(bare).size() == bare.clips.size());
    // Followers alone move nothing, but where Death drops them.
    Document still = bare;
    for (PhysicsBody& body : still.models[0].physics.bodies)
        body.motion = BodyMotion::Kinematic;
    CHECK(UnbakedPhysicsClips(still) == std::vector<u32>{kDeath});
    // A body with no shape follows its bone.
    for (PhysicsBody& body : still.models[0].physics.bodies)
        body.shapes.clear();
    CHECK(UnbakedPhysicsClips(still).empty());

    // Off: the animation alone. On: what baking every one of them by hand writes.
    const u64 off = MdxHashWith(bare, false);
    REQUIRE(off != 0);
    Document baked = bare;
    flakes::StagePhysics host;
    const BakeHooks hooks = host.BakeHooks();
    for (const u32 clip : BakeOrder(baked, UnbakedPhysicsClips(baked))) {
        const BakeRun run = SimulateClip(baked, clip, hooks);
        REQUIRE(run.complete);
        REQUIRE(BakeClip(baked, run).ok);
    }
    const u64 button = MdxHashWith(baked, false);
    CHECK(button != off);
    CHECK(MdxHashWith(bare, true) == button);
}

// Where an export's bake spends its time on a big model: WDX_BAKE_TIMING_WEM
// names a `.wem` (a World of Warcraft character has hundreds of clips).
TEST_CASE("the export's bake, timed by its parts", "[.bake-timing]") {
    const char* named = std::getenv("WDX_BAKE_TIMING_WEM");
    if (named == nullptr)
        SKIP("set WDX_BAKE_TIMING_WEM to a .wem");
    std::optional<Document> read = Parser().parse(named);
    REQUIRE(read);
    Document document = std::move(*read);
    ::whiteout::models::cross::CrossM2Looping(document);
    const u32 limit = std::getenv("WDX_BAKE_TIMING_CLIPS") ? std::atoi(std::getenv("WDX_BAKE_TIMING_CLIPS")) : ~0u;
    std::vector<u32> clips = BakeOrder(document, UnbakedPhysicsClips(document));
    if (clips.size() > limit)
        clips.resize(limit);
    {
        std::vector<f32> lengths;
        f32 total = 0.0f;
        for (const u32 clip : clips) {
            lengths.push_back(document.clips[clip].duration);
            total += document.clips[clip].duration;
        }
        std::sort(lengths.rbegin(), lengths.rend());
        std::printf("[bake-timing] %.1f s of clips; the longest %.1f, %.1f, %.1f s\n", total,
                    lengths.size() > 0 ? lengths[0] : 0.0f, lengths.size() > 1 ? lengths[1] : 0.0f,
                    lengths.size() > 2 ? lengths[2] : 0.0f);
    }
    flakes::StagePhysics host;
    const BakeHooks hooks = host.BakeHooks();
    using Clock = std::chrono::steady_clock;
    const auto since = [](Clock::time_point t) { return std::chrono::duration<f64>(Clock::now() - t).count(); };
    f64 inputs = 0, simulate = 0, bake = 0, copy = 0;
    u64 steps = 0;
    auto t = Clock::now();
    Document sources = document;
    copy = since(t);
    const bool exportOnly = std::getenv("WDX_BAKE_TIMING_EXPORT_ONLY") != nullptr;
    for (const u32 clip : exportOnly ? std::vector<u32>{} : clips) {
        t = Clock::now();
        BakeInputs(document, clip);
        inputs += since(t);
        t = Clock::now();
        const BakeRun run = SimulateClip(sources, clip, hooks);
        simulate += since(t);
        steps += run.recorded();
        t = Clock::now();
        const BakeReport report = BakeClip(document, run);
        bake += since(t);
        CHECK(report.ok);
    }
    std::printf("[bake-timing] %zu clips, %llu steps: copy %.2f s, inputs %.2f s, simulate %.2f s (%.1f us a step), "
                "bake %.2f s\n",
                clips.size(), static_cast<unsigned long long>(steps), copy, inputs, simulate,
                steps ? simulate * 1e6 / static_cast<f64>(steps) : 0.0, bake);
    // The export's own, on every thread.
    std::optional<Document> again = Parser().parse(named);
    REQUIRE(again);
    ::whiteout::models::cross::CrossM2Looping(*again);
    Diagnostics out;
    t = Clock::now();
    const u32 threads = std::getenv("WDX_BAKE_TIMING_THREADS") ? std::atoi(std::getenv("WDX_BAKE_TIMING_THREADS")) : 0u;
    const u32 baked = BakeForExport(*again, &flakes::StagePhysics::OwnBakeHooks, {}, out, &clips, threads);
    std::printf("[bake-timing] BakeForExport: %u clips in %.2f s\n", baked, since(t));
}

TEST_CASE("a .m2 clip bakes as the game plays it, once or looping", "[physics][bake][export]") {
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    // The import read 0x20, which says where the keys are, as the looping.
    document.clips[kStand].native.set("animationId", i64{0});
    document.clips[kStand].looping = false;
    document.clips[kDeath].native.set("animationId", i64{1});
    document.clips[kDeath].looping = true;
    document.clips[kWalk].looping = false;
    CHECK(::whiteout::models::cross::CrossM2Looping(document) == 2u);
    CHECK(document.clips[kStand].looping);
    CHECK_FALSE(document.clips[kDeath].looping);
    // A clip with no animation id is no `.m2` clip.
    CHECK_FALSE(document.clips[kWalk].looping);
    CHECK(::whiteout::models::cross::CrossM2Looping(document) == 0u);
}

TEST_CASE("an export's bake says how far it got, and stops when asked", "[physics][bake][export]") {
    Warrior warrior = MakeWarrior();
    Document bare = warrior.document;
    for (Clip& clip : bare.clips)
        clip.physics.reset();
    const std::vector<u32> clips = UnbakedPhysicsClips(bare);
    REQUIRE(clips.size() > 2);
    struct Said {
        bool reducing;
        u32 done;
        u32 total;
    };
    std::vector<Said> said;
    BakeExportWatch watch;
    watch.progress = [&](bool reducing, u32 done, u32 total) { said.push_back({reducing, done, total}); };
    Document all = bare;
    Diagnostics out;
    CHECK(BakeForExport(all, &flakes::StagePhysics::OwnBakeHooks, {}, out, &clips, 2, &watch) == clips.size());
    // Every clip counted in turn, then the reduction, each up to its total.
    u32 next = 0;
    bool reducing = false;
    for (const Said& s : said) {
        if (s.reducing) {
            reducing = true;
            CHECK(s.done <= s.total);
            continue;
        }
        CHECK_FALSE(reducing);
        CHECK(s.total == clips.size());
        CHECK(s.done == next++);
    }
    CHECK(next == clips.size() + 1);
    if (reducing)
        CHECK(said.back().done == said.back().total);

    // Asked to stop once a clip is in, the rest keep their animation alone.
    std::atomic<bool> stop{false};
    BakeExportWatch halt;
    halt.progress = [&](bool, u32 done, u32) {
        if (done >= 1)
            stop = true;
    };
    halt.cancelled = [&] { return stop.load(); };
    Document part = bare;
    const u32 baked = BakeForExport(part, &flakes::StagePhysics::OwnBakeHooks, {}, out, &clips, 1, &halt);
    CHECK(baked >= 1);
    CHECK(baked < clips.size());
}

namespace {

/// The `AnimationData` id the client spells @p name.
u16 AnimationIdNamed(std::string_view name) {
    for (u32 id = 0; id < 0xFFFF; ++id)
        if (::whiteout::m2::animationName(static_cast<u16>(id)) == name)
            return static_cast<u16>(id);
    return 0xFFFF;
}

} // namespace

TEST_CASE("an export writes the clips its Animations tab keeps, under the names it gave", "[physics][bake][export]") {
    Warrior warrior = MakeWarrior();
    Document document = warrior.document;
    for (Clip& clip : document.clips)
        clip.physics.reset();
    // A `.m2`'s clips: two Stands, a dance and Death. The decays are no `.m2` clip.
    const u16 dance = AnimationIdNamed("EmoteDance");
    REQUIRE(dance != 0xFFFF);
    document.clips[kStand].native.set("animationId", i64{0});
    document.clips[kWalk].native.set("animationId", i64{0});
    document.clips[kWalk].native.set("variationIndex", i64{1});
    document.clips[kAttack].native.set("animationId", i64{dance});
    document.clips[kDeath].native.set("animationId", i64{1});
    const std::vector<flakes::ClipKind> kinds = flakes::ClipKindsOf(document);
    CHECK(kinds[kStand] == flakes::ClipKind::Basic);
    CHECK(kinds[kAttack] == flakes::ClipKind::Cinematic);
    CHECK(kinds[kDecayFlesh] == flakes::ClipKind::Other);
    // A spell effect's Hold and Decay are its Stand and Death, so the games play them.
    Document effect;
    for (const char* word : {"Stand", "Hold", "Decay"})
        effect.clips.emplace_back().native.set("animationId", i64{AnimationIdNamed(word)});
    CHECK(flakes::ClipKindsOf(effect) == std::vector<flakes::ClipKind>(3, flakes::ClipKind::Basic));
    CHECK(flakes::ExportedClipNames(effect, {}, flakes::ClipNaming::Mdx) ==
          std::vector<std::string>{"Birth", "Stand", "Death"});
    CHECK(flakes::ExportedClipNames(effect, {true, false, true}, flakes::ClipNaming::Mdx) ==
          std::vector<std::string>{"Stand", "", "Death"});

    // The tab's names: a variant is numbered among the clips kept.
    const Document clips = flakes::ClipsOf(document);
    const std::vector<std::string> all = flakes::ExportedClipNames(clips, {}, flakes::ClipNaming::Mdx);
    CHECK(all[kStand] == "Stand");
    CHECK(all[kWalk] == "Stand - 1");
    CHECK(all[kAttack] == "Cinematic Dance");
    CHECK(all[kDecayFlesh] == document.clips[kDecayFlesh].name);
    std::vector<bool> keep(document.clips.size(), true);
    keep[kStand] = false;
    keep[kAttack] = false;
    const std::vector<std::string> picked = flakes::ExportedClipNames(clips, keep, flakes::ClipNaming::Mdx);
    CHECK(picked[kStand].empty());
    CHECK(picked[kWalk] == "Stand");
    // The `.m3` export restates a World of Warcraft model's alone.
    CHECK(flakes::ExportedClipNames(clips, {}, flakes::ClipNaming::M3)[kWalk] == document.clips[kWalk].name);
    Document wow = clips;
    wow.defaultProfile = ProfileId::Wow;
    const std::vector<std::string> m3 = flakes::ExportedClipNames(wow, {}, flakes::ClipNaming::M3);
    CHECK(m3[kStand] == "Stand 01");
    CHECK(m3[kWalk] == "Stand 02");
    CHECK(flakes::ExportedClipNames(clips, {}, flakes::ClipNaming::Own)[kWalk] == document.clips[kWalk].name);

    // What the picks leave: the clips left out gone, a recording following its
    // clip, and one of a clip left out dropped.
    const std::vector<flakes::ClipPick> picks = {{kStand, false, {}}, {kAttack, false, {}}, {kDeath, true, "Death Swim"}};
    Document left = document;
    std::vector<std::shared_ptr<const BakeRun>> runs;
    auto onDeath = std::make_shared<BakeRun>();
    onDeath->clip = kDeath;
    runs.push_back(onDeath);
    auto onDance = std::make_shared<BakeRun>();
    onDance->clip = kAttack;
    runs.push_back(onDance);
    Diagnostics out;
    flakes::PickExportClips(left, picks, &runs, out);
    REQUIRE(left.clips.size() == document.clips.size() - 2);
    REQUIRE(runs.size() == 1);
    CHECK(runs[0]->clip == kDeath - 2);

    // The file: the names the tab showed, and the one it was given over the table's.
    const fs::path scratch = fs::temp_directory_path() / "physics_bake_clips";
    fs::create_directories(scratch);
    flakes::MdxExportRequest request;
    request.subject.document = &document;
    request.subject.outPath = scratch / "clips.mdx";
    request.subject.modelName = "clips";
    request.options.textures = false;
    request.options.clips = picks;
    std::vector<flakes::io::ExportStage> stages;
    flakes::io::ExportProgress progress;
    progress.stage = [&](flakes::io::ExportStage stage, u32) { stages.push_back(stage); };
    request.subject.progress = &progress;
    const flakes::MdxExportReport report = flakes::ExportModelAsMdx(request);
    REQUIRE(report.ok);
    const ::whiteout::mdx::Model written = ::whiteout::mdx::Parser().parse(request.subject.outPath.string());
    std::vector<std::string> names;
    for (const auto& sequence : written.sequences)
        names.push_back(sequence.name);
    CHECK(names == std::vector<std::string>{picked[kWalk], "Death Swim", picked[kDecayFlesh], picked[kDecayBone]});
    REQUIRE_FALSE(stages.empty());
    CHECK(stages.front() == flakes::io::ExportStage::Converting);
    CHECK(stages.back() == flakes::io::ExportStage::Writing);

    // StarCraft II's file takes the given name the same way.
    flakes::io::M3ExportOptions m3Options;
    const flakes::io::M3ExportResult m3File = flakes::io::ConvertWemToM3(left, m3Options);
    REQUIRE(m3File.ok());
    CHECK(std::any_of(m3File.model->sequences.begin(), m3File.model->sequences.end(),
                      [](const auto& sequence) { return sequence.name == "Death Swim"; }));
}

TEST_CASE("S6 G-B6 the .m3 switches read as StarCraft II reads them are the rule's", "[physics][bake][export]") {
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    PhysicsSet& physics = document.models[0].physics;
    const PhysicsRig& rig = physics.rigs.front();
    // An exempt member, a member keyed Dynamic in Stand with a hand-back, and
    // a Blend the game has no field for.
    physics.body(rig.bodies[1])->exemptFromRagdoll = true;
    whiteout::flakes::edit::WriteSpans(document, 0, kStand, {whiteout::flakes::edit::SwitchRow::Kind::Body, rig.bodies[2]},
                                       {{300, 700, 500}});
    const Document staged = StagedForSc2(document, false);
    CHECK(Sc2Disagreements(document, staged) == 0u);
    // Folded: no Ragdoll now or Blend channel reaches the file.
    for (const AnimChannel& channel : staged.models[0].animChannels.channels)
        CHECK_FALSE((channel.target.kind == TrackTarget::Kind::Physics &&
                     (channel.target.channel == Channel::PhysicsRagdoll || channel.target.channel == Channel::PhysicsBlend)));
    // Every body is kept: the chains move in every clip.
    CHECK(staged.models[0].physics.bodies.size() == physics.bodies.size());
    // Each body rests as the rule says, so a clip keys only where it leaves
    // that: Walk switches nothing, the figure resting off and the chains on.
    for (const PhysicsBody& body : staged.models[0].physics.bodies) {
        const u32 channel = FindPhysicsChannel(staged.models[0], body.id, Channel::PhysicsDynamic);
        const SubTrack* track = channel != kInvalidIndex ? FindSubTrack(staged.clips[kWalk], channel) : nullptr;
        CHECK((track == nullptr || track->times.empty()));
    }
}

namespace {

/// The force field nodes of @p model, by the Local channel each pushes on.
std::map<u32, const Node*> FieldsByChannel(const Model& model) {
    std::map<u32, const Node*> out;
    for (const Node& node : model.nodes.nodes)
        if (const ForceFieldPayload* field = std::get_if<ForceFieldPayload>(&node.payload))
            out[field->channels] = &node;
    return out;
}

} // namespace

TEST_CASE("a World of Warcraft rig goes to StarCraft II with its gravity scale and sprung twists said its way",
          "[physics][bake][export]") {
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    PhysicsSet& physics = document.models[0].physics;
    const auto bodyOn = [&](u32 node) { return const_cast<PhysicsBody*>(physics.firstBodyOn(node)); };
    // The ponytail floats at half its weight and the cape falls at twice it.
    for (const u32 node : warrior.ponytail)
        bodyOn(node)->gravityScale = 0.5f;
    for (const u32 node : warrior.cape)
        bodyOn(node)->gravityScale = 2.0f;
    // The ponytail's first joint springs its twist back, as a shoulder's motor
    // does; the cape's first is a hinge with a motor.
    const auto jointInto = [&](u32 node) -> PhysicsJoint& {
        const u32 id = bodyOn(node)->id;
        return *std::find_if(physics.joints.begin(), physics.joints.end(),
                             [&](const PhysicsJoint& joint) { return joint.bodyB == id; });
    };
    PhysicsJoint& shoulder = jointInto(warrior.ponytail.front());
    shoulder.motor = JointMotorMode::Position;
    shoulder.angularSpring = JointSpring{1.0f, 0.7f};
    shoulder.limitEnabled = true;
    shoulder.lower = -0.35f;
    shoulder.upper = 0.35f;
    PhysicsJoint& hinge = jointInto(warrior.cape.front());
    hinge.kind = JointKind::Revolute;
    hinge.motor = JointMotorMode::Position;
    hinge.angularSpring = JointSpring{1.0f, 0.7f};
    CHECK(NeedsPhysicsFit(document, ProfileId::Sc2));

    const Document staged = StagedForSc2(document, false);
    const Model& model = staged.models[0];
    const std::map<u32, const Node*> fields = FieldsByChannel(model);
    // One field a body: the warrior's bodies take Local 1, and eleven are free.
    CHECK(fields.size() == warrior.ponytail.size() + warrior.cape.size());
    const f32 gravity = PhysicsHostFor(Game::StarCraft).gravity.length() /
                        RescaleFactorBetween(document.defaultProfile, ProfileId::Sc2);
    for (const auto& [channel, node] : fields) {
        const ForceFieldPayload& field = std::get<ForceFieldPayload>(node->payload);
        CHECK(node->parent == kInvalidNode);
        CHECK(field.kind == ForceKind::Directional);
        CHECK(field.unbounded);
        CHECK(field.affectsBodies);
        CHECK_FALSE(field.affectsParticles);
        CHECK(std::popcount(channel) == 1);
        CHECK((channel & 0x1u) == 0u);
    }
    for (const PhysicsBody& body : model.physics.bodies) {
        CHECK(body.gravityScale == 1.0f);
        const u32 own = body.forceChannels & 0xFFFEu;
        const bool chain = std::find(warrior.ponytail.begin(), warrior.ponytail.end(), body.node) != warrior.ponytail.end() ||
                           std::find(warrior.cape.begin(), warrior.cape.end(), body.node) != warrior.cape.end();
        CHECK(std::popcount(own) == (chain ? 1 : 0));
        if (!chain || fields.count(own) == 0)
            continue;
        // Pushed the rest of the way, from where its mass sits at rest.
        const ForceFieldPayload& field = std::get<ForceFieldPayload>(fields.at(own)->payload);
        const bool floats = std::find(warrior.ponytail.begin(), warrior.ponytail.end(), body.node) != warrior.ponytail.end();
        CHECK(field.strength == Catch::Approx((floats ? 0.5f : -1.0f) * gravity));
        const Matrix44f frame = ToMatrix(model.nodes.worldBind(body.node));
        const Vector3f mid = (body.shapes.front().points[0] + body.shapes.front().points[1]) * 0.5f;
        const Vector3f centre{mid.x * frame.data[0][0] + mid.y * frame.data[1][0] + mid.z * frame.data[2][0] + frame.data[3][0],
                              mid.x * frame.data[0][1] + mid.y * frame.data[1][1] + mid.z * frame.data[2][1] + frame.data[3][1],
                              mid.x * frame.data[0][2] + mid.y * frame.data[1][2] + mid.z * frame.data[2][2] + frame.data[3][2]};
        const u32 at = static_cast<u32>(fields.at(own) - model.nodes.nodes.data());
        CHECK((model.nodes.worldBind(at).translation - centre).length() < 1e-2f);
    }
    // The sprung twist is held; the hinge's motor is the export's to drop.
    const auto stagedJoint = [&](u32 id) {
        return *std::find_if(model.physics.joints.begin(), model.physics.joints.end(),
                             [&](const PhysicsJoint& joint) { return joint.id == id; });
    };
    const PhysicsJoint heldTwist = stagedJoint(shoulder.id);
    CHECK(heldTwist.limitEnabled);
    CHECK(heldTwist.lower == -kHeldTwist);
    CHECK(heldTwist.upper == kHeldTwist);
    CHECK(heldTwist.motor == JointMotorMode::Off);
    CHECK(heldTwist.angularSpring.hz == 0.0f);
    CHECK(stagedJoint(hinge.id).motor == JointMotorMode::Position);

    // Written, each field is a `FOR_` at the game's own gravity.
    flakes::StagePhysics host;
    const StageHooks hooks = host.Hooks();
    flakes::io::M3ExportOptions options;
    options.stageHooks = &hooks;
    const flakes::io::M3ExportResult result = flakes::io::ConvertWemToM3(document, options);
    REQUIRE(result.ok());
    CHECK(result.model->forces.size() == fields.size());
    for (const ::whiteout::m3::Force& force : result.model->forces) {
        const f32 strength = force.strength.initValue;
        CHECK((strength == Catch::Approx(0.5f * 8.8f) || strength == Catch::Approx(-8.8f)));
    }
}

TEST_CASE("bodies past the free Local channels share a field with those that fall alike nearby",
          "[physics][bake][export]") {
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    PhysicsSet& physics = document.models[0].physics;
    // Every body of the warrior falls, at three weights.
    u32 index = 0;
    for (PhysicsBody& body : physics.bodies) {
        body.motion = BodyMotion::Dynamic;
        body.gravityScale = index++ % 3 == 0 ? 0.5f : 0.75f;
    }
    REQUIRE(physics.bodies.size() > 15);
    Diagnostics out;
    const u32 made = CarryGravityScale(document, ProfileId::Sc2, 9.8f, out);
    CHECK(made == 15);
    const std::map<u32, const Node*> fields = FieldsByChannel(document.models[0]);
    CHECK(fields.size() == 15);
    for (const PhysicsBody& body : physics.bodies) {
        CHECK(body.gravityScale == 1.0f);
        const u32 own = body.forceChannels & 0xFFFEu;
        REQUIRE(std::popcount(own) == 1);
        CHECK(fields.count(own) == 1);
    }
    // Nothing left to carry: the second call makes none.
    CHECK(CarryGravityScale(document, ProfileId::Sc2, 9.8f, out) == 0);
}

TEST_CASE("S6 G-B6 a baked clip goes to StarCraft II from its source or as its keys", "[physics][bake][export]") {
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    const Document unbaked = document;
    flakes::StagePhysics host;
    const BakeHooks hooks = host.BakeHooks();
    const BakeRun run = SimulateClip(document, kWalk, hooks);
    REQUIRE(BakeClip(document, run).ok);
    // From the source (D6's default): the switches of the clip as if unbaked.
    const Document live = StagedForSc2(document, false);
    CHECK(Sc2Disagreements(unbaked, live) == 0u);
    // As its keys: every body off in the baked clip, the rest as the rule says.
    const Document keys = StagedForSc2(document, true);
    std::vector<u8> read;
    for (u32 k = 0; k <= 60; ++k) {
        read = Sc2Reads(keys, kWalk, static_cast<f32>(k) / 60.0f, read);
        CHECK(std::all_of(read.begin(), read.end(), [](u8 on) { return on == 0; }));
    }
}

TEST_CASE("S6 the bake's Problems rows", "[physics][bake][simulate]") {
    namespace edit = whiteout::flakes::edit;
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    const auto rows = [&](edit::ProblemKind kind) {
        std::vector<edit::PhysicsProblem> out;
        for (const edit::PhysicsProblem& row : edit::FindProblems(document, 0))
            if (row.kind == kind)
                out.push_back(row);
        return out;
    };
    // Every clip set up, none baked; Attack goes to a Stand not baked.
    CHECK(rows(edit::ProblemKind::NotBaked).size() == kWarriorClips);
    std::vector<edit::PhysicsProblem> goes = rows(edit::ProblemKind::GoesToUnbaked);
    REQUIRE(goes.size() == 1);
    CHECK(goes[0].clip == kStand);
    CHECK(goes[0].fix == edit::ProblemFix::Bake);

    // Stand baked, then its settings changed: out of date; a key of it
    // edited: its baked keys edited.
    flakes::StagePhysics host;
    const BakeRun run = SimulateClip(document, kStand, host.BakeHooks());
    REQUIRE(BakeClip(document, run).ok);
    CHECK(rows(edit::ProblemKind::NotBaked).size() == kWarriorClips - 1);
    CHECK(rows(edit::ProblemKind::GoesToUnbaked).empty());
    CHECK(rows(edit::ProblemKind::OutOfDate).empty());
    document.clips[kStand].physics->preheat = 5;
    const std::vector<edit::PhysicsProblem> stale = rows(edit::ProblemKind::OutOfDate);
    REQUIRE(stale.size() == 1);
    CHECK(stale[0].fix == edit::ProblemFix::Rebake);
    CHECK(rows(edit::ProblemKind::BakedEdited).empty());
    const u32 written = document.clips[kStand].physics->baked->channels.front();
    for (SubTrackContainer& container : document.clips[kStand].containers)
        for (SubTrack& track : container.subTracks)
            if (track.channel == written && !track.times.empty())
                track.times.back() -= 0.001f;
    CHECK(rows(edit::ProblemKind::BakedEdited).size() == 1);

    // Decay Flesh continues Death's drop; a key turning it off at 0 would
    // stand the corpse up. Its Fix clears the clip's keys.
    edit::WriteSpans(document, 0, kDecayFlesh, {edit::SwitchRow::Kind::Rig, warrior.rig}, {});
    const std::vector<edit::PhysicsProblem> undone = rows(edit::ProblemKind::CarriedUndone);
    REQUIRE(undone.size() == 1);
    CHECK(undone[0].clip == kDecayFlesh);
    const edit::AnimEdit cleared = edit::FixClipProblem(document, 0, undone[0]);
    CHECK_FALSE(cleared.empty());
    CHECK(rows(edit::ProblemKind::CarriedUndone).empty());

    // An On death ragdoll mixing Dynamic and Follows members; a Dynamic body
    // in no ragdoll.
    CHECK(rows(edit::ProblemKind::MixedDeathRig).empty());
    document.models[0].physics.rigs.front().start = RigStart::OnDeath;
    CHECK(rows(edit::ProblemKind::MixedDeathRig).size() == 1);
    PhysicsRig& rig = document.models[0].physics.rigs.front();
    const u32 loose = rig.bodies.back();
    rig.bodies.pop_back();
    const std::vector<edit::PhysicsProblem> alone = rows(edit::ProblemKind::LooseDynamic);
    REQUIRE(alone.size() == 1);
    CHECK(alone[0].picks.front().id == loose);
}

// ---- A bake over a constrained node --------------------------------------------

namespace {

/// @p clip's keys and @p model's stages at @p seconds, as the editor plays them.
Pose PlayedPose(const Document& document, u32 clip, f32 seconds) {
    Mix mix;
    mix.plays.push_back(Play{clip, seconds, 1.0f, false});
    const Animator animator(document, 0);
    Pose pose;
    animator.evaluate(mix, pose);
    StageRunner(document, 0).constrain(animator, mix, pose);
    return pose;
}

/// @p node's @p channel with @p sub, declared when @p model has none.
u32 StageChannel(Model& model, u32 node, Channel channel, u32 sub) {
    for (const AnimChannel& entry : model.animChannels.channels)
        if (entry.target.kind == TrackTarget::Kind::Node && entry.target.node == node &&
            entry.target.channel == channel && entry.target.sub == sub)
            return entry.id;
    AnimChannel made;
    made.id = model.animChannels.nextFreeId();
    made.target.kind = TrackTarget::Kind::Node;
    made.target.node = node;
    made.target.channel = channel;
    made.target.sub = sub;
    made.valueType = geom::AttrType::F32;
    return model.animChannels.add(made);
}

/// One stepped key per pair of @p keys, (seconds, value), on @p clip.
void KeyStepped(Clip& clip, u32 channel, const std::vector<std::pair<f32, f32>>& keys) {
    SubTrack track;
    track.channel = channel;
    track.interp = Interpolation::Step;
    for (const auto& [at, value] : keys) {
        track.times.push_back(at);
        const u8* bytes = reinterpret_cast<const u8*>(&value);
        track.values.insert(track.values.end(), bytes, bytes + sizeof(f32));
    }
    clip.containers.front().subTracks.push_back(std::move(track));
}

} // namespace

TEST_CASE("a bake over a constrained node plays as recorded, the constraint on, off or part on",
          "[physics][bake]") {
    // The cape's second link swings on its body in Stand, and a constraint
    // drives it too. At play the constraint runs again over the baked keys: a
    // Link carried them a second time through its offset, and an Orientation
    // replaced them. Where the bake writes the node the constraint is off now,
    // so the clip plays the recording whatever the constraint says.
    struct Variant {
        const char* name;
        StageKind kind;
        std::vector<std::pair<f32, f32>> keys; ///< A Link's Enabled, else the weight.
    };
    const Variant variants[] = {
        {"a Link riding the head", StageKind::Link, {{0.0f, 1.0f}}},
        {"a Link switched off half-way", StageKind::Link, {{0.0f, 1.0f}, {0.5f, 0.0f}}},
        {"a Link half on", StageKind::Link, {{0.0f, 0.5f}}},
        {"an Orientation on", StageKind::Orientation, {{0.0f, 1.0f}}},
        {"an Orientation half on", StageKind::Orientation, {{0.0f, 0.5f}}},
    };
    for (const Variant& variant : variants) {
        INFO(variant.name);
        Warrior warrior = MakeWarrior();
        Document& document = warrior.document;
        Model& model = warrior.model();
        Clip& stand = document.clips[kStand];
        // Every step a key, and no seam blended over the recording.
        stand.physics->tolerance = 0.0f;
        stand.physics->match = LoopMatch::Off;
        const u32 node = warrior.cape[1];
        PoseStage stage;
        stage.id = 1;
        stage.name = variant.name;
        stage.kind = variant.kind;
        stage.driven = {node};
        // A Link's source rides where its Enabled is keyed on; an Orientation's
        // pulls by its weight.
        const bool link = variant.kind == StageKind::Link;
        stage.sources = {StageSource{1, kHead, link ? 0.0f : 1.0f}};
        stage.keepOffset = !link;
        CaptureStageOffset(document, 0, stage);
        model.poseStages.push_back(stage);
        KeyStepped(stand,
                   StageChannel(model, node, link ? Channel::StageSourceEnabled : Channel::StageWeight,
                                link ? StageSub(1, 1) : StageSub(1)),
                   variant.keys);
        const Document original = document;

        const BakeRun run = RunOn(document, kStand);
        REQUIRE(run.complete);
        const BakeReport report = BakeClip(document, run);
        REQUIRE(report.ok);
        f32 moved = 0.0f, turned = 0.0f, swing = 0.0f;
        const Quaternion first = FromMatrix(RecordedAt(original, run, run.first).frame[node]).rotation;
        for (u32 i = 0; i <= run.steps; ++i) {
            const Pose recorded = RecordedAt(original, run, run.first + i);
            const Pose played = PlayedPose(document, kStand, static_cast<f32>(i) * run.dt);
            for (const u32 n : {node, warrior.cape[2]}) {
                moved = std::max(moved, (OriginOf(played.frame[n]) - OriginOf(recorded.frame[n])).length());
                turned = std::max(turned, TurnDegrees(FromMatrix(played.frame[n]).rotation,
                                                      FromMatrix(recorded.frame[n]).rotation));
            }
            swing = std::max(swing, TurnDegrees(first, FromMatrix(recorded.frame[node]).rotation));
        }
        std::printf("[bake] %-30s: the recording swings %.2f deg; played off it by %.2e units, %.3f deg\n",
                    variant.name, static_cast<double>(swing), static_cast<double>(moved), static_cast<double>(turned));
        CHECK(swing > 1.0f);
        CHECK(moved < 1e-3f);
        CHECK(turned < 0.05f);

        // And the Unbake gives the clip and the channels back as they were.
        UnbakeClip(document, kStand);
        CHECK(ReflectBytes(document.clips[kStand].containers) == ReflectBytes(original.clips[kStand].containers));
        CHECK(ReflectBytes(document.models[0].animChannels) == ReflectBytes(original.models[0].animChannels));
    }
}

// ---- A constraint reads what the run simulates ----------------------------------

namespace {

/// A capsule body on the warrior's sword: one no ragdoll holds, or a member of
/// the warrior's that follows until the drop.
u32 SwordBody(Warrior& warrior, bool loose) {
    Model& model = warrior.model();
    // Whatever the ragdoll made of the sword goes first.
    for (const PhysicsBody& was : std::vector<PhysicsBody>(model.physics.bodies)) {
        if (was.node != kSword)
            continue;
        for (PhysicsRig& rig : model.physics.rigs)
            std::erase(rig.bodies, was.id);
        std::erase_if(model.physics.joints,
                      [&](const PhysicsJoint& joint) { return joint.bodyA == was.id || joint.bodyB == was.id; });
        std::erase_if(model.physics.bodies, [&](const PhysicsBody& body) { return body.id == was.id; });
    }
    PhysicsShape shape;
    shape.kind = PhysicsShapeKind::Capsule;
    shape.radius = 1.5f;
    shape.points = {Vector3f{0, 0, 0}, Vector3f{40, 0, 0}};
    shape.material.density = 400.0f;
    PhysicsBody body;
    body.id = model.physics.allocateId();
    body.node = kSword;
    body.motion = loose ? BodyMotion::Dynamic : BodyMotion::Kinematic;
    body.shapes = {shape};
    model.physics.bodies.push_back(body);
    if (!loose)
        model.physics.rigs.front().bodies.push_back(body.id);
    return body.id;
}

/// The sword linked to the right hand, on in every clip.
void LinkSword(Warrior& warrior) {
    PoseStage stage;
    stage.id = 1;
    stage.name = "sword in hand";
    stage.kind = StageKind::Link;
    stage.driven = {kSword};
    stage.sources = {StageSource{1, kHandR, 1.0f}};
    warrior.model().poseStages.push_back(stage);
}

/// Whether a body on @p node is the simulation's at @p step of @p run.
bool SimulatedAt(const Model& model, const BakeRun& run, u32 step, u32 node) {
    const BodySwitch* switches = run.switchesAt(step);
    for (u32 b = 0; switches != nullptr && b < run.bodies; ++b)
        if (model.physics.bodies[b].node == node && switches[b].active)
            return true;
    return false;
}

/// The farthest @p node plays, half-way between two of @p run's steps from
/// @p first to @p last, from the middle of where it plays on them, over how
/// far it goes between them: under 1 unless something throws it mid-step.
/// @p where gets the step it is worst after.
f32 MidStepFlick(const Document& document, const BakeRun& run, u32 node, u32 first, u32 last, u32* where = nullptr) {
    f32 worst = 0.0f;
    for (u32 i = first; i < last && i < run.steps; ++i) {
        const f32 t = static_cast<f32>(i) * run.dt;
        const Vector3f a = OriginOf(PlayedPose(document, run.clip, t).frame[node]);
        const Vector3f b = OriginOf(PlayedPose(document, run.clip, t + run.dt).frame[node]);
        const Vector3f mid = OriginOf(PlayedPose(document, run.clip, t + run.dt * 0.5f).frame[node]);
        const f32 flick = (mid - (a + b) * 0.5f).length() / ((b - a).length() + 0.05f);
        if (flick > worst) {
            worst = flick;
            if (where != nullptr)
                *where = i;
        }
    }
    return worst;
}

} // namespace

TEST_CASE("a linked node stays with the hand the ragdoll takes, and its own body leaves from there",
          "[physics][bake]") {
    // The sword rides the right hand by a Link. Death drops the ragdoll at 0.6
    // and hands the sword to its own body at 0.9. In between the hand is the
    // simulation's: the sword goes down with it, in the run and in the keys
    // alike, and at 0.9 it carries on from the hand rather than from where the
    // animation would have held it.
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    Model& model = warrior.model();
    Clip& death = document.clips[kDeath];
    death.physics->tolerance = 0.0f;
    const u32 body = SwordBody(warrior, true);
    LinkSword(warrior);
    KeyStepped(death, PhysicsSwitchChannel(model, body, Channel::PhysicsDynamic), {{0.0f, 0.0f}, {0.9f, 1.0f}});
    const Document original = document;

    const BakeRun run = RunOn(document, kDeath);
    REQUIRE(run.complete);
    REQUIRE(BakeClip(document, run).ok);
    u32 drop = run.steps, own = run.steps;
    for (u32 i = run.steps; i-- > 0;) {
        if (SimulatedAt(model, run, run.first + i, kForearmR))
            drop = i;
        if (SimulatedAt(model, run, run.first + i, kSword))
            own = i;
    }
    REQUIRE(drop + 4 < own);
    REQUIRE(own + 4 < run.steps);

    const auto apart = [&](const Pose& pose) { return (OriginOf(pose.frame[kSword]) - OriginOf(pose.frame[kHandR])).length(); };
    const f32 held = apart(RecordedAt(original, run, run.first + drop - 1));
    f32 slipped = 0.0f, fell = 0.0f, moved = 0.0f, turned = 0.0f;
    for (u32 i = drop; i <= run.steps; ++i) {
        const Pose recorded = RecordedAt(original, run, run.first + i);
        const Pose played = PlayedPose(document, kDeath, static_cast<f32>(i) * run.dt);
        if (i < own) {
            slipped = std::max(slipped, std::abs(apart(recorded) - held));
            const Pose animated = PlayedPose(original, kDeath, static_cast<f32>(i) * run.dt);
            fell = std::max(fell, (OriginOf(recorded.frame[kHandR]) - OriginOf(animated.frame[kHandR])).length());
        }
        moved = std::max(moved, (OriginOf(played.frame[kSword]) - OriginOf(recorded.frame[kSword])).length());
        turned = std::max(turned, TurnDegrees(FromMatrix(played.frame[kSword]).rotation,
                                              FromMatrix(recorded.frame[kSword]).rotation));
    }
    // Where its own body starts: no farther in that step than in the steps beside it.
    const auto at = [&](u32 i) { return OriginOf(PlayedPose(document, kDeath, static_cast<f32>(i) * run.dt).frame[kSword]); };
    const f32 jump = (at(own) - at(own - 1)).length();
    const f32 beside = std::max((at(own - 1) - at(own - 2)).length(), (at(own + 1) - at(own)).length());
    const f32 flick = MidStepFlick(document, run, kSword, drop - 2, own + 2);
    std::printf("[bake] the hand falls %.1f units off its animation; the sword slips %.2e from it, plays %.2e units and "
                "%.3f deg off the recording, moves %.2f where its body starts (%.2f beside), mid-step %.2f\n",
                static_cast<double>(fell), static_cast<double>(slipped), static_cast<double>(moved),
                static_cast<double>(turned), static_cast<double>(jump), static_cast<double>(beside),
                static_cast<double>(flick));
    CHECK(fell > 3.0f);
    CHECK(slipped < 0.05f);
    CHECK(moved < 0.05f);
    CHECK(turned < 0.5f);
    CHECK(jump < 2.0f * beside + 0.5f);
    CHECK(flick < 1.0f);
}

TEST_CASE("a bake leaves a constrained node it never simulates to its constraint", "[physics][bake]") {
    // The sword follows the hand and has keys of its own over the Link. Its
    // body follows too in Stand and in Attack, where only the chains swing:
    // the loop's match and the cross-fade into Stand are for what the run
    // moved, so the sword's keys, its Link and how it plays stay as they were.
    for (const u32 baked : {static_cast<u32>(kStand), static_cast<u32>(kAttack)}) {
        INFO(baked);
        Warrior warrior = MakeWarrior();
        Document& document = warrior.document;
        Model& model = warrior.model();
        SwordBody(warrior, false);
        LinkSword(warrior);
        using warrior_detail::About;
        const Vector3f x{1, 0, 0}, z{0, 0, 1};
        const u32 turn = warrior_detail::NodeChannel(model, kSword, Channel::Rotation);
        const u32 move = warrior_detail::NodeChannel(model, kSword, Channel::Translation);
        for (const u32 c : {static_cast<u32>(kStand), static_cast<u32>(kAttack)}) {
            Clip& clip = document.clips[c];
            const f32 length = clip.duration;
            warrior_detail::Key<Quaternion>(clip, warrior_detail::NodeChannel(model, kForearmR, Channel::Rotation),
                                            Interpolation::Slerp, {0.0f, length * 0.5f, length},
                                            {About(z, 0.0f), About(z, 0.9f), About(z, 0.0f)});
            warrior_detail::Key<Quaternion>(clip, turn, Interpolation::Slerp, {0.0f, length * 0.3f, length * 0.6f, length},
                                            {About(x, 0.0f), About(x, 0.8f), About(x, -0.5f), About(x, 0.0f)});
            warrior_detail::Key<Vector3f>(clip, move, Interpolation::Linear, {0.0f, length * 0.3f, length},
                                          {{0, 0, 0}, {0, 0, 6}, {0, 0, 0}});
        }
        const Document original = document;
        // Stand first where the clip goes to it, as Bake all orders them.
        if (baked == kAttack) {
            const BakeRun stand = RunOn(document, kStand);
            REQUIRE(stand.complete);
            REQUIRE(BakeClip(document, stand).ok);
        }
        const BakeRun run = RunOn(document, baked);
        REQUIRE(run.complete);
        const BakeReport report = BakeClip(document, run);
        REQUIRE(report.ok);
        CHECK(report.nodes > 0);
        const PhysicsBake& record = *document.clips[baked].physics->baked;
        CHECK(std::find(record.channels.begin(), record.channels.end(), turn) == record.channels.end());
        CHECK(std::find(record.channels.begin(), record.channels.end(), move) == record.channels.end());
        const AnimChannel* weight = StageWeightChannel(model, model.poseStages.front());
        CHECK((weight == nullptr || FindSubTrack(document.clips[baked], weight->id) == nullptr));
        f32 moved = 0.0f, turned = 0.0f;
        for (f32 t = 0.0f; t <= document.clips[baked].duration; t += 0.001f) {
            const Pose before = PlayedPose(original, baked, t);
            const Pose after = PlayedPose(document, baked, t);
            moved = std::max(moved, (OriginOf(after.frame[kSword]) - OriginOf(before.frame[kSword])).length());
            turned = std::max(turned, TurnDegrees(FromMatrix(after.frame[kSword]).rotation,
                                                  FromMatrix(before.frame[kSword]).rotation));
        }
        std::printf("[bake] clip %u: the sword plays %.2e units, %.3f deg off what it played before the bake\n", baked,
                    static_cast<double>(moved), static_cast<double>(turned));
        CHECK(moved < 0.01f);
        CHECK(turned < 0.05f);
    }
}

TEST_CASE("a limb's IK is written whole where the bake takes one of its bones", "[physics][bake]") {
    // The right arm reaches by IK, and the hand's body alone is handed to the
    // simulation for a stretch of Stand. The stage goes off there, so the
    // bones it still placed are written with the hand, as the run had them.
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    Model& model = warrior.model();
    Clip& stand = document.clips[kStand];
    stand.physics->tolerance = 0.0f;
    stand.physics->match = LoopMatch::Off;
    PoseStage stage;
    stage.id = 1;
    stage.name = "arm";
    stage.kind = StageKind::LimbIk;
    stage.driven = {kUpperArmR, kForearmR, kHandR};
    stage.targets = {kMarker};
    model.poseStages.push_back(stage);
    // The elbow a little bent, so the limb has a plane to bend in.
    using warrior_detail::About;
    warrior_detail::Key<Quaternion>(stand, warrior_detail::NodeChannel(model, kForearmR, Channel::Rotation),
                                    Interpolation::Slerp, {0.0f, stand.duration},
                                    {About(Vector3f{0, 0, 1}, 0.6f), About(Vector3f{0, 0, 1}, 0.6f)});
    u32 hand = 0;
    for (const PhysicsBody& body : model.physics.bodies)
        if (body.node == kHandR)
            hand = body.id;
    REQUIRE(hand != 0);
    KeyStepped(stand, PhysicsSwitchChannel(model, hand, Channel::PhysicsDynamic),
               {{0.0f, 0.0f}, {0.3f, 1.0f}, {0.6f, 0.0f}});
    const Document original = document;

    const BakeRun run = RunOn(document, kStand);
    REQUIRE(run.complete);
    REQUIRE(BakeClip(document, run).ok);
    f32 moved = 0.0f, turned = 0.0f, reach = 0.0f;
    bool simulated = false;
    for (u32 i = 0; i <= run.steps; ++i) {
        const Pose recorded = RecordedAt(original, run, run.first + i);
        const Pose played = PlayedPose(document, kStand, static_cast<f32>(i) * run.dt);
        const Pose keyed = KeyedPose(original, kStand, static_cast<f32>(i) * run.dt);
        simulated = simulated || SimulatedAt(model, run, run.first + i, kHandR);
        CHECK_FALSE(SimulatedAt(model, run, run.first + i, kForearmR));
        // What the stage does to the forearm: it is not at rest under its keys.
        reach = std::max(reach, TurnDegrees(FromMatrix(recorded.frame[kForearmR]).rotation,
                                            FromMatrix(keyed.frame[kForearmR]).rotation));
        for (const u32 n : {static_cast<u32>(kUpperArmR), static_cast<u32>(kForearmR), static_cast<u32>(kHandR)}) {
            moved = std::max(moved, (OriginOf(played.frame[n]) - OriginOf(recorded.frame[n])).length());
            turned = std::max(turned, TurnDegrees(FromMatrix(played.frame[n]).rotation,
                                                  FromMatrix(recorded.frame[n]).rotation));
        }
    }
    u32 where = 0;
    const f32 flick = MidStepFlick(document, run, kForearmR, 0, run.steps, &where);
    std::printf("[bake] the IK turns the forearm %.1f deg; the arm plays %.2e units, %.3f deg off the recording, "
                "mid-step %.2f (after step %u)\n",
                static_cast<double>(reach), static_cast<double>(moved), static_cast<double>(turned),
                static_cast<double>(flick), where);
    CHECK(simulated);
    CHECK(reach > 5.0f);
    CHECK(moved < 0.05f);
    CHECK(turned < 0.5f);
    CHECK(flick < 1.0f);
}

TEST_CASE("a Link switches on the millisecond its key is read", "[physics][bake]") {
    // The sword leaves the hand at 0.517 s. A 60 Hz step at 31/60 s reads that
    // key, the tracks being read by the millisecond: the Link has switched
    // there too, so the sword stays where the hand left it.
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    Model& model = warrior.model();
    LinkSword(warrior);
    KeyStepped(document.clips[kAttack], StageChannel(model, kSword, Channel::StageSourceEnabled, StageSub(1, 1)),
               {{0.0f, 1.0f}, {0.517f, 0.0f}});
    const auto at = [&](f32 seconds) { return OriginOf(PlayedPose(document, kAttack, seconds).frame[kSword]); };
    const Vector3f rest{0, -44, 76};
    const Vector3f before = at(0.516f);
    CHECK((before - rest).length() > 5.0f);
    CHECK((at(31.0f / 60.0f) - before).length() < 0.5f);
    CHECK((at(0.6f) - before).length() < 0.5f);
}

// ---- A key set on a baked clip is the clip's own ---------------------------------

TEST_CASE("a key set on a baked clip stays through the next bake, and holds until the simulation takes its bone",
          "[physics][bake]") {
    // The sword rides the right hand by a Link, on keys of its own: the pose it
    // starts in and, at the clip's end, where another animation left it lying.
    // Death drops the ragdoll at 0.6 and hands the sword to its own body at
    // 0.9, so the bake keys the sword from there and that last key is under
    // its keys. Then, in Animations and on the baked clip, the sword is posed
    // again at frame 0.
    Warrior warrior = MakeWarrior();
    Document& document = warrior.document;
    Model& model = warrior.model();
    Clip& death = document.clips[kDeath];
    death.physics->tolerance = 0.0f;
    const u32 body = SwordBody(warrior, true);
    LinkSword(warrior);
    KeyStepped(death, PhysicsSwitchChannel(model, body, Channel::PhysicsDynamic), {{0.0f, 0.0f}, {0.9f, 1.0f}});
    using warrior_detail::About;
    const Vector3f x{1, 0, 0};
    const u32 turn = warrior_detail::NodeChannel(model, kSword, Channel::Rotation);
    const u32 move = warrior_detail::NodeChannel(model, kSword, Channel::Translation);
    warrior_detail::Key<Quaternion>(death, turn, Interpolation::Slerp, {0.0f, death.duration},
                                    {About(x, 0.0f), About(x, 1.2f)});
    warrior_detail::Key<Vector3f>(death, move, Interpolation::Linear, {0.0f, death.duration}, {{0, 0, 0}, {30, 0, -20}});
    const auto bake = [&] {
        const BakeRun run = RunOn(document, kDeath);
        REQUIRE(run.complete);
        REQUIRE(BakeClip(document, run).ok);
        return run;
    };
    bake();
    const auto track = [&](u32 channel) -> SubTrack* {
        for (SubTrackContainer& container : document.clips[kDeath].containers)
            for (SubTrack& each : container.subTracks)
                if (each.channel == channel)
                    return &each;
        return nullptr;
    };
    const Vector3f grip{0, 0, 4};
    const Quaternion held = About(x, 0.4f);
    REQUIRE(track(move) != nullptr);
    REQUIRE(track(turn) != nullptr);
    REQUIRE(track(move)->times.front() == 0.0f);
    REQUIRE(track(turn)->times.front() == 0.0f);
    std::memcpy(track(move)->values.data(), &grip, sizeof grip);
    std::memcpy(track(turn)->values.data(), &held, sizeof held);
    // The clip's own keys: none of the bake's was edited, and it is out of date.
    CHECK_FALSE(BakedKeysEdited(document, kDeath));
    CHECK_FALSE(BakeInDate(document, kDeath));

    const BakeRun run = bake();
    CHECK(BakeInDate(document, kDeath));
    CHECK(std::memcmp(track(move)->values.data(), &grip, sizeof grip) == 0);
    CHECK(std::memcmp(track(turn)->values.data(), &held, sizeof held) == 0);
    u32 own = run.steps;
    for (u32 i = run.steps; i-- > 0;)
        if (SimulatedAt(model, run, run.first + i, kSword))
            own = i;
    REQUIRE(own > 8);
    REQUIRE(own + 4 < run.steps);
    // Up to where its body takes it the sword is as it was posed: the key the
    // bake's keys cover, which the baked clip does not show, pulls it nowhere.
    const Animator animator(document, 0);
    f32 slid = 0.0f, rolled = 0.0f;
    for (u32 i = 0; i < own; ++i) {
        Mix mix;
        mix.plays.push_back(Play{kDeath, static_cast<f32>(i) * run.dt, 1.0f, false});
        Pose pose;
        animator.sample(mix, pose, true);
        slid = std::max(slid, (pose.local[kSword].translation - grip).length());
        rolled = std::max(rolled, TurnDegrees(pose.local[kSword].rotation, held));
    }
    std::printf("[bake] keyed on the baked clip, the sword's own keys slide %.2e units and turn %.3f deg before its "
                "body takes it at step %u\n",
                static_cast<double>(slid), static_cast<double>(rolled), own);
    CHECK(slid < 1e-3f);
    CHECK(rolled < 0.05f);
    // Unbaked: the pose, held to where the body took the sword, then the key that was under the bake's.
    UnbakeClip(document, kDeath);
    REQUIRE(track(move) != nullptr);
    REQUIRE(track(move)->times.size() == 3u);
    CHECK(std::memcmp(track(move)->values.data(), &grip, sizeof grip) == 0);
    CHECK(std::memcmp(track(move)->values.data() + sizeof grip, &grip, sizeof grip) == 0);
    CHECK(std::abs(track(move)->times[1] - static_cast<f32>(own) * run.dt) < 1e-4f);
    CHECK(track(move)->times[2] == death.duration);
}

// ---- G-M6 (EDIT_MODE_PHYSICS_MODES_PLAN.md §10): In the game ----------------

TEST_CASE("G-M6 In the game counts what simulates and its bakes, or when each body goes and what the export drops",
          "[physics][bake][modes]") {
    // The humanoid's ragdoll On death, its last body a tail of its own that
    // runs Always; Stand, Walk and Death.
    const auto make = [] {
        Document document = physics_fixture::Humanoid();
        REQUIRE_FALSE(flakes::edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty());
        PhysicsSet& physics = document.models[0].physics;
        physics.rigs.front().start = RigStart::OnDeath;
        PhysicsRig tail;
        tail.id = physics.allocateId();
        tail.name = "Tail";
        tail.start = RigStart::Always;
        tail.bodies = {physics.rigs.front().bodies.back()};
        physics.rigs.front().bodies.pop_back();
        physics.rigs.push_back(tail);
        for (const char* name : {"Stand", "Walk", "Death"}) {
            Clip clip;
            clip.name = name;
            clip.model = 0;
            clip.duration = 1.0f;
            document.clips.push_back(clip);
        }
        return document;
    };
    const auto bake = [](Document& document, u32 clip) {
        document.clips[clip].physics.emplace().baked.emplace();
        document.clips[clip].physics->baked->inputs = BakeInputs(document, clip);
    };
    // Warcraft III: the tail swings in all three, the ragdoll falls in Death.
    Document document = make();
    flakes::edit::GameLine line = flakes::edit::GameLineOf(document, 0, ProfileId::Wc3Reforged);
    CHECK(line.simulated == 3);
    CHECK(line.baked == 0);
    bake(document, 2);
    line = flakes::edit::GameLineOf(document, 0, ProfileId::Wc3Reforged);
    CHECK(line.baked == 1);
    CHECK(line.inDate == 1);
    // An edit to what the bake read makes it old.
    document.models[0].physics.bodies.front().linearDamping += 1.0f;
    line = flakes::edit::GameLineOf(document, 0, ProfileId::Wc3Reforged);
    CHECK(line.baked == 1);
    CHECK(line.inDate == 0);
    for (u32 clip = 0; clip < 3; ++clip)
        bake(document, clip);
    line = flakes::edit::GameLineOf(document, 0, ProfileId::Wc3Reforged);
    CHECK(line.simulated == 3);
    CHECK(line.baked == 3);
    CHECK(line.inDate == 3);

    // StarCraft II: the tail on from the start, the ragdoll let go in Death.
    Document sc2 = make();
    sc2.declare(ProfileId::Sc2);
    sc2.defaultProfile = ProfileId::Sc2;
    const u32 bodies = static_cast<u32>(sc2.models[0].physics.bodies.size());
    line = flakes::edit::GameLineOf(sc2, 0, ProfileId::Sc2);
    CHECK(line.onFromStart == 1);
    CHECK(line.letGoInDeath >= 1);
    CHECK(line.letGoInOther == 0);
    CHECK(line.onFromStart + line.letGoInDeath + line.neverOn == bodies);
    // A ragdoll no clip moves is left out of the export, and named.
    const u32 tail = sc2.models[0].physics.rigs.back().id;
    sc2.models[0].physics.rigs.back().start = RigStart::Never;
    line = flakes::edit::GameLineOf(sc2, 0, ProfileId::Sc2);
    CHECK(std::any_of(line.exportChanges.begin(), line.exportChanges.end(), [&](const flakes::edit::GameLine::Change& c) {
        return c.code == DiagCode::PhysicsRigDropped && c.record == tail;
    }));
}

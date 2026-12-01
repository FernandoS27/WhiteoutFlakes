// ============================================================================
// Diablo II Resurrected animation in the viewer (D2R_MODELS_PLAN.md P5).
//
// The composition first: a unit skeleton's bind locals, composed down the
// hierarchy as D2rLocalMatrix composes a sampled pose, must land on the
// inverse of each bone's stored inverse world, or no animated pose can be
// trusted. Then what a unit plays: its state machine's states as the clip
// list, weapon classes, crossfades, the rest state, root motion held in place.
//
// `[install]`: reads the install through CASC. Without one it skips, and
// skipped is not passed.
// ============================================================================

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "io/d2r/d2r_animation.h"
#include "io/d2r/d2r_asset_cache.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/d2r/d2r_paths.h"
#include "io/d2r/d2r_unit_assembly.h"
#include "io/file_content_provider.h"

#include <whiteout/models/d2r/animation.h>
#include <whiteout/models/d2r/skeleton.h>
#include <whiteout/models/d2r/unit.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace ::whiteout;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
using ::whiteout::flakes::io::D2rAnimation;
using ::whiteout::flakes::io::D2rAssetCache;
using ::whiteout::flakes::io::D2rModelAdapter;
using ::whiteout::flakes::io::D2rPlayerItems;
using ::whiteout::flakes::io::FileContentProvider;
namespace d2r = ::whiteout::models::d2r;
namespace rm = ::whiteout::flakes::renderer::model;

namespace {

struct Install {
    FileContentProvider reader;
    std::unique_ptr<D2rAssetCache> cache;
};

std::unique_ptr<Install> OpenInstall() {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D2r);
    if (root.empty())
        return nullptr;
    auto install = std::make_unique<Install>();
    install->reader.SetGame(ProductId::D2r);
    install->reader.SetInstallPath(root);
    install->cache = std::make_unique<D2rAssetCache>(&install->reader);
    return install;
}

std::shared_ptr<D2rModelAdapter> Assemble(Install& install, const std::string& path,
                                          const D2rPlayerItems& items = {}) {
    const auto bytes = install.reader.ReadFile(::whiteout::flakes::io::D2rCascPath(path));
    if (!bytes || bytes->empty())
        return nullptr;
    return ::whiteout::flakes::io::AssembleD2rUnit(path, *bytes, *install.cache, items);
}

i32 SequenceNamed(const D2rAnimation& anim, std::string_view name) {
    const auto seqs = anim.Sequences();
    for (usize i = 0; i < seqs.size(); ++i)
        if (seqs[i].name == name)
            return static_cast<i32>(i);
    return -1;
}

i32 NodeNamed(const D2rModelAdapter& adapter, std::string_view name) {
    for (usize n = 0; n < adapter.NodeCount(); ++n)
        if (adapter.NodeName(n) == name && adapter.NodeGraft(n) == -1)
            return static_cast<i32>(n);
    return -1;
}

rm::FrameState PoseAt(const D2rModelAdapter& adapter, i32 sequence, i32 ms, i32 elapsedMs = -1) {
    flakes::ClipRef clip;
    clip.sequence = sequence;
    clip.timeMs = ms;
    clip.elapsedMs = elapsedMs < 0 ? ms : elapsedMs;
    clip.loop = true;
    return adapter.Evaluate(flakes::PoseRequest::OneClip(clip));
}

f32 Largest(const rm::FrameState& a, const rm::FrameState& b) {
    f32 most = 0.0f;
    for (usize n = 0; n < a.boneWorldMatrices.size(); ++n)
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                most = std::max(most, std::fabs(a.boneWorldMatrices[n].data[r][c] -
                                                b.boneWorldMatrices[n].data[r][c]));
    return most;
}

// The worst element-wise miss between a skeleton's composed bind locals and
// the inverses of its stored inverse worlds; and how many bones carry a
// scale/shear that is not the identity.
struct Composed {
    f32 worst = 0.0f;
    usize worstBone = 0;
    usize scaled = 0;
};

Composed ComposeBinds(const d2r::Skeleton& skeleton) {
    Composed out;
    std::vector<Matrix44f> world(skeleton.bones.size());
    for (usize b = 0; b < skeleton.bones.size(); ++b) {
        const d2r::Bone& bone = skeleton.bones[b];
        const Matrix44f local = ::whiteout::flakes::io::D2rLocalMatrix(bone.local);
        world[b] = bone.parent >= 0 ? local * world[static_cast<usize>(bone.parent)] : local;
        Matrix44f inverse;
        std::memcpy(&inverse.data[0][0], bone.inverseWorld.data(), sizeof(f32) * 16);
        const Matrix44f stored = Matrix44f::inverse(inverse);
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) {
                const f32 miss = std::fabs(world[b].data[r][c] - stored.data[r][c]);
                if (miss > out.worst) {
                    out.worst = miss;
                    out.worstBone = b;
                }
            }
        const auto& s = bone.local.scaleShear;
        const bool identity = s == std::array<f32, 9>{1, 0, 0, 0, 1, 0, 0, 0, 1};
        if ((bone.local.flags & d2r::BoneTransform::HasScaleShear) && !identity) {
            ++out.scaled;
            std::printf(
                "[d2r-anim]   '%s' scale/shear %.4g %.4g %.4g / %.4g %.4g %.4g / %.4g %.4g %.4g\n",
                bone.name.c_str(), s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7], s[8]);
        }
    }
    return out;
}

} // namespace

TEST_CASE("Diablo II Resurrected unit skeletons compose to their stored binds", "[d2r][install]") {
    auto install = OpenInstall();
    if (!install)
        SKIP("no Diablo II Resurrected install found");
    for (const char* unitPath :
         {"data/hd/character/enemy/fallen1.json", "data/hd/character/player/barbarian.json",
          "data/hd/character/enemy/skeleton1.json", "data/hd/character/player/amazon.json"}) {
        CAPTURE(unitPath);
        const auto unit = install->cache->Unit(unitPath);
        REQUIRE(unit);
        const auto skeleton = install->cache->Skeleton(unit->skeletonPath);
        REQUIRE(skeleton);
        const Composed c = ComposeBinds(*skeleton);
        std::printf("[d2r-anim] %s: %zu bones, worst miss %.3g at '%s', %zu with a scale/shear\n",
                    unitPath, skeleton->bones.size(), static_cast<double>(c.worst),
                    skeleton->bones[c.worstBone].name.c_str(), c.scaled);
        CHECK(c.worst < 1e-4f);
    }
}

TEST_CASE("Fallen plays its state machine", "[d2r][install]") {
    auto install = OpenInstall();
    if (!install)
        SKIP("no Diablo II Resurrected install found");
    auto fallen = Assemble(*install, "data/hd/character/enemy/fallen1.json");
    REQUIRE(fallen);
    D2rAnimation* anim = fallen->Animation();
    REQUIRE(anim);

    // A monster has hth alone.
    CHECK(std::vector<std::string>(anim->WeaponClasses().begin(), anim->WeaponClasses().end()) ==
          std::vector<std::string>{"hth"});
    for (const auto& s : anim->Sequences())
        std::printf("[d2r-anim] fallen1: '%s' group %d, %zu clip(s), %s\n", s.name.c_str(),
                    static_cast<int>(s.group), s.clips.size(), s.loops ? "loops" : "once");
    const i32 neutral = SequenceNamed(*anim, "Neutral");
    const i32 walk = SequenceNamed(*anim, "Walk");
    const i32 attack = SequenceNamed(*anim, "Attack1");
    REQUIRE(neutral >= 0);
    REQUIRE(walk >= 0);
    REQUIRE(attack >= 0);
    CHECK(fallen->RestSequence() == neutral);
    // Cast, Skill3 and Skill4 name clips the set does not have.
    CHECK(SequenceNamed(*anim, "Cast") < 0);
    CHECK(SequenceNamed(*anim, "Skill3") < 0);
    // Walk binds walk and walk2; the first plays.
    CHECK(anim->ClipNames(walk) == std::vector<std::string>{"walk", "walk2"});
    CHECK(anim->ClipChoice(walk) == 0);
    // The aim layers, and the clip no state names.
    CHECK(SequenceNamed(*anim, "Layers: HeadAimLayer_Yaw") >= 0);
    CHECK(SequenceNamed(*anim, "Other clips: sequence") >= 0);
    CHECK(anim->Sequences()[static_cast<usize>(walk)].loops);
    CHECK_FALSE(anim->Sequences()[static_cast<usize>(attack)].loops);

    const auto table = fallen->GetSequences();
    REQUIRE(table.size() == anim->Sequences().size());
    CHECK(table[static_cast<usize>(walk)].endMs > 0);
    CHECK(table[static_cast<usize>(attack)].nonLooping);

    // Each pair of states fades over the machine's own time.
    const flakes::TransitionPolicy policy = fallen->DefaultTransition();
    CHECK(policy.crossFade);
    CHECK(policy.style == flakes::TransitionStyle::TwoSlot);
    std::printf("[d2r-anim] fallen1: neutral -> attack1 %d ms, -> walk %d ms, default %d ms\n",
                policy.BlendInFor(neutral, attack), policy.BlendInFor(neutral, walk),
                policy.blendInMs);
    CHECK(policy.BlendInFor(neutral, walk) >= 0);

    // The walk moves the body, and holds the unit in place.
    const i32 length = table[static_cast<usize>(walk)].endMs;
    const rm::FrameState start = PoseAt(*fallen, walk, 0);
    const rm::FrameState half = PoseAt(*fallen, walk, length / 2);
    const rm::FrameState bind = fallen->Evaluate(flakes::PoseRequest{});
    CHECK(Largest(start, half) > 0.05f);
    CHECK(Largest(start, bind) > 0.01f);
    const i32 root = NodeNamed(*fallen, "root");
    REQUIRE(root == 1);
    // Held: bone 0's local is the identity, so it sits on the basis.
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK_THAT(half.boneWorldMatrices[1].data[r][c],
                       Catch::Matchers::WithinAbs(half.boneWorldMatrices[0].data[r][c], 1e-5));

    // Let travel, the root moves with the clip and keeps what each loop moved.
    anim->SetHoldInPlace(false);
    const rm::FrameState travelled = PoseAt(*fallen, walk, length / 2, length * 3 + length / 2);
    const rm::FrameState once = PoseAt(*fallen, walk, length / 2);
    anim->SetHoldInPlace(true);
    const auto at = [](const rm::FrameState& f, usize n) {
        return Vector3f{f.boneWorldMatrices[n].data[3][0], f.boneWorldMatrices[n].data[3][1],
                        f.boneWorldMatrices[n].data[3][2]};
    };
    const Vector3f a = at(once, 1), b = at(travelled, 1), held = at(half, 1);
    std::printf("[d2r-anim] fallen1 walk root: held (%.2f %.2f %.2f), travelling (%.2f %.2f %.2f), "
                "three loops on (%.2f %.2f %.2f)\n",
                held.x, held.y, held.z, a.x, a.y, a.z, b.x, b.y, b.z);
    for (const char* bone : {"translate", "anim", "spine_01_bind_jnt"}) {
        const i32 n = NodeNamed(*fallen, bone);
        REQUIRE(n > 0);
        const Vector3f p0 = at(start, static_cast<usize>(n)), p1 = at(half, static_cast<usize>(n));
        std::printf("[d2r-anim] fallen1 walk %s: (%.2f %.2f %.2f) -> (%.2f %.2f %.2f)\n", bone,
                    p0.x, p0.y, p0.z, p1.x, p1.y, p1.z);
    }

    // A layer plays over Neutral; another clip plays on its own.
    const i32 yaw = SequenceNamed(*anim, "Layers: HeadAimLayer_Yaw");
    CHECK(Largest(PoseAt(*fallen, yaw, 0), bind) > 0.01f);
}

TEST_CASE("The Barbarian plays his states for a weapon class", "[d2r][install]") {
    auto install = OpenInstall();
    if (!install)
        SKIP("no Diablo II Resurrected install found");
    const auto t0 = std::chrono::steady_clock::now();
    D2rPlayerItems items;
    items[5] = "data/hd/items/weapon/sword/broad_sword.json";
    auto barbarian = Assemble(*install, "data/hd/character/player/barbarian.json", items);
    const auto t1 = std::chrono::steady_clock::now();
    REQUIRE(barbarian);
    D2rAnimation* anim = barbarian->Animation();
    REQUIRE(anim);
    const std::vector<std::string> classes(anim->WeaponClasses().begin(),
                                           anim->WeaponClasses().end());
    std::string listed;
    for (const auto& c : classes)
        listed += c + " ";
    std::printf("[d2r-anim] barbarian: %zu sequences, classes %s\n", anim->Sequences().size(),
                listed.c_str());
    CHECK(anim->WeaponClass() == "hth");
    REQUIRE(std::find(classes.begin(), classes.end(), "1hs") != classes.end());

    // His player modes are named by their entries only (PMODE_ATTACK1).
    const i32 hthAttack = SequenceNamed(*anim, "Attack1");
    REQUIRE(hthAttack >= 0);
    CHECK(anim->ClipNames(hthAttack) == std::vector<std::string>{"hth_attack1"});
    REQUIRE(SequenceNamed(*anim, "Neutral") >= 0);
    CHECK(barbarian->RestSequence() == SequenceNamed(*anim, "Neutral"));

    const u32 generation = anim->Generation();
    REQUIRE(anim->SetWeaponClass("1hs"));
    CHECK(anim->Generation() != generation);
    CHECK_FALSE(anim->SetWeaponClass("nothing"));
    const i32 attack = SequenceNamed(*anim, "Attack1");
    const i32 walk = SequenceNamed(*anim, "Walk");
    REQUIRE(attack >= 0);
    REQUIRE(walk >= 0);
    CHECK(anim->ClipNames(attack) == std::vector<std::string>{"1hs_attack1"});
    // A state the class does not bind plays its hth clip.
    const i32 death = SequenceNamed(*anim, "Death");
    REQUIRE(death >= 0);
    CHECK(anim->ClipNames(death) == std::vector<std::string>{"hth_death"});

    // First play of a clip unpacks its curves; the next does not.
    const auto table = barbarian->GetSequences();
    const i32 length = table[static_cast<usize>(attack)].endMs;
    const auto t2 = std::chrono::steady_clock::now();
    const rm::FrameState early = PoseAt(*barbarian, attack, length / 4);
    const auto t3 = std::chrono::steady_clock::now();
    const rm::FrameState late = PoseAt(*barbarian, attack, (length * 3) / 4);
    const auto t4 = std::chrono::steady_clock::now();
    CHECK(Largest(early, late) > 0.05f);
    CHECK(Largest(early, PoseAt(*barbarian, walk, length / 4)) > 0.05f);
    const auto ms = [](auto a, auto b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    std::printf("[d2r-anim] barbarian: assembled in %.1f ms; 1hs_attack1 first pose %.2f ms, "
                "next %.3f ms\n",
                ms(t0, t1), ms(t2, t3), ms(t3, t4));

    // Which clips carry root motion: bone 0 let travel, start against end.
    anim->SetHoldInPlace(false);
    usize moving = 0;
    for (usize s = 0; s < table.size(); ++s) {
        const auto first = PoseAt(*barbarian, static_cast<i32>(s), 0).boneWorldMatrices[1];
        const auto last =
            PoseAt(*barbarian, static_cast<i32>(s), table[s].endMs - 1).boneWorldMatrices[1];
        const f32 d =
            std::hypot(last.data[3][0] - first.data[3][0], last.data[3][1] - first.data[3][1],
                       last.data[3][2] - first.data[3][2]);
        if (d > 0.01f && moving++ < 12)
            std::printf("[d2r-anim] barbarian 1hs '%s' root moves %.2f\n", table[s].name.c_str(),
                        d);
    }
    std::printf("[d2r-anim] barbarian 1hs: %zu of %zu sequences move their root\n", moving,
                table.size());
    anim->SetHoldInPlace(true);

    // What bone 0 holds in the Barbarian's and Fallen's own sets, at start,
    // middle and end: what holding it in place zeroes.
    for (const char* path : {"data/hd/character/player/barbarian/animation/combined.animations",
                             "data/hd/character/enemy/fallen1/animation/combined.animations"}) {
        const auto set = install->cache->Animations(path);
        REQUIRE(set);
        const std::vector<std::string> rootName{"root"};
        usize placed = 0, turned = 0, flags6 = 0;
        for (u32 c = 0; c < set->clips().size(); ++c) {
            const auto binding = set->bind(c, rootName);
            flags6 += set->clips()[c].rootAccumulation == 6 ? 1 : 0;
            if (binding[0] < 0)
                continue;
            bool p = false, t = false;
            for (const f32 f : {0.0f, 0.5f, 1.0f}) {
                d2r::BoneTransform root;
                set->sample(c, set->clips()[c].duration * f, false, binding, std::span(&root, 1));
                p |= std::hypot(root.position.x, root.position.y, root.position.z) > 1e-3f;
                t |= std::fabs(std::fabs(root.orientation.w) - 1.0f) > 1e-4f;
            }
            placed += p ? 1 : 0;
            turned += t ? 1 : 0;
        }
        std::printf("[d2r-anim] %s: %zu clips, %zu with AccumulationFlags 6, bone 0 placed in %zu, "
                    "turned in %zu\n",
                    path, set->clips().size(), flags6, placed, turned);
    }
}

TEST_CASE("Every Diablo II Resurrected unit poses every state finitely",
          "[d2r][install][.d2r-sweep]") {
    auto install = OpenInstall();
    if (!install)
        SKIP("no Diablo II Resurrected install found");
    std::vector<std::string> units;
    for (const char* folder :
         {"data/hd/character/enemy", "data/hd/character/npc", "data/hd/character/player"})
        for (const std::string& path : install->reader.ListFiles(folder, false))
            if (path.size() > 5 && path.compare(path.size() - 5, 5, ".json") == 0)
                units.push_back(::whiteout::flakes::io::D2rGamePathKey(path));
    std::sort(units.begin(), units.end());
    units.erase(std::unique(units.begin(), units.end()), units.end());

    usize playing = 0, silent = 0, poses = 0, withoutRest = 0, nonFinite = 0;
    for (const std::string& path : units) {
        auto unit = Assemble(*install, path);
        if (!unit)
            continue;
        D2rAnimation* anim = unit->Animation();
        if (!anim || anim->Sequences().empty()) {
            ++silent;
            std::printf("[d2r-anim] %s plays nothing\n", path.c_str());
            continue;
        }
        ++playing;
        if (anim->WeaponClass() != "hth")
            std::printf("[d2r-anim] %s starts in %s\n", path.c_str(), anim->WeaponClass().c_str());
        const i32 rest = unit->RestSequence();
        if (rest < 0 || anim->Sequences()[static_cast<usize>(rest)].name != "Neutral") {
            ++withoutRest;
            std::printf("[d2r-anim] %s has no Neutral; it rests in '%s'\n", path.c_str(),
                        rest < 0 ? "(none)"
                                 : anim->Sequences()[static_cast<usize>(rest)].name.c_str());
        }
        const std::vector<std::string> classes(anim->WeaponClasses().begin(),
                                               anim->WeaponClasses().end());
        for (const std::string& cls : classes) {
            REQUIRE(anim->SetWeaponClass(cls));
            const auto table = unit->GetSequences();
            for (usize s = 0; s < table.size(); ++s) {
                // Players' sets are shared by every class: the first class
                // samples each clip, the others only their own.
                if (cls != classes.front() &&
                    anim->Sequences()[s].group == D2rAnimation::Group::Other)
                    continue;
                const rm::FrameState pose = PoseAt(*unit, static_cast<i32>(s), table[s].endMs / 2);
                ++poses;
                for (const Matrix44f& m : pose.boneWorldMatrices)
                    for (int r = 0; r < 4; ++r)
                        for (int c = 0; c < 4; ++c)
                            if (!std::isfinite(m.data[r][c])) {
                                ++nonFinite;
                                r = c = 4;
                            }
            }
        }
    }
    std::printf(
        "[d2r-anim] sweep: %zu units play, %zu play nothing, %zu without Neutral, %zu poses, "
        "%zu non-finite\n",
        playing, silent, withoutRest, poses, nonFinite);
    CHECK(nonFinite == 0);
    CHECK(playing >= 250);
}

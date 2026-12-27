// ============================================================================
// Diablo IV players dressed from their parts (D4_SUPPORT_PLAN.md P8).
//
// `[install]`: every class and gender draws bare with no slot missing but an
// empty helm, and the parts' base bones are the body's, by hash and order;
// five `arItemTiers` outfits per class dress with every style found; a helm
// whose hair state hides the hair keeps the beard and the face; a druid
// stands human unless told its form. Without an install it skips, and skipped
// is not passed.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "io/d4/d4_animation.h"
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_player.h"
#include "io/file_content_provider.h"
#include "renderer/particle/d4/d4_emitter_desc.h"
#include "renderer/profiles/diablo4/d4_persona.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/appearance.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/player.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace ::whiteout;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
namespace fio = ::whiteout::flakes::io;
namespace d4 = ::whiteout::sno::d4;
namespace rp = ::whiteout::flakes::renderer::profiles::diablo4;

namespace {

struct Install {
    flakes::io::FileContentProvider reader;
    std::unique_ptr<fio::D4AssetCache> cache;
    const d4::Game* game = nullptr;
};

// One open per run: the CoreTOC takes a second.
Install* OpenInstall() {
    static std::unique_ptr<Install> install = [] {
        flakes::io::FileContentProvider probe;
        const std::string root = probe.GamePath(ProductId::D4);
        if (root.empty())
            return std::unique_ptr<Install>();
        auto in = std::make_unique<Install>();
        in->reader.SetGame(ProductId::D4);
        in->reader.SetInstallPath(root);
        in->cache = std::make_unique<fio::D4AssetCache>(&in->reader);
        in->game = in->cache->Game();
        return in;
    }();
    return install.get();
}

struct Player {
    std::string name;
    d4::Actor actor;
    d4::PlayerClass playerClass;
};

// Every class's male and female actor.
std::vector<Player> Players(const d4::Game& game) {
    std::vector<Player> out;
    for (const sno::TocEntry& e : game.toc().entriesForGroup(sno::SnoGroup::PlayerClass)) {
        const auto pc = game.playerClass(e.snoId);
        if (!pc)
            continue;
        for (const i32 id : {pc->actorMale, pc->actorFemale}) {
            const sno::TocEntry* a = id >= 0 ? game.find(id) : nullptr;
            const auto actor = id >= 0 ? game.actor(id) : std::nullopt;
            if (a && actor)
                out.push_back({a->name, *actor, *pc});
        }
    }
    return out;
}

const d4::SubObject& SubObjectOf(const fio::D4Assembly& a, const fio::D4Assembly::Piece& p) {
    return a.parts[p.part].appearance.chunks[p.chunk].lods[0].subObjects[p.subObject];
}

bool Draws(const fio::D4Assembly& a, i32 type) {
    return std::any_of(a.pieces.begin(), a.pieces.end(),
                       [&](const auto& p) { return SubObjectOf(a, p).nameInfo.type == type; });
}

std::string Joined(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& l : lines)
        out += l + " ";
    return out;
}

// Whether the actor's set holds a piece for @p slot at @p style.
bool Provides(const d4::Actor& actor, fio::D4Slot slot, u32 style) {
    const u32 hash = d4::hashLowerColon(fio::D4SlotCode(slot));
    for (const auto& [app, infos] : actor.nameInfosPerAppearance)
        for (const d4::NameInfo& n : infos)
            if (n.type == 5 && n.slotHash == hash && n.style == style)
                return true;
    return false;
}

fio::D4PlayerDesc Outfit(const d4::Game& game, const d4::Actor& actor, const d4::ItemTier& tier) {
    return fio::D4PlayerDesc::Tier(game, actor, tier);
}

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool IsBeast(const std::string& shader) {
    return shader.find("druid_wereform") != std::string::npos;
}

} // namespace

TEST_CASE("Every D4 class and gender draws bare, on the body's bones", "[d4][player][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;

    const auto players = Players(game);
    REQUIRE(players.size() >= 10);
    for (const Player& p : players) {
        INFO(p.name);
        REQUIRE(fio::IsD4Dressed(p.actor));
        std::vector<std::string> issues;
        const auto a = fio::AssembleD4Player(game, p.actor, fio::D4PlayerDesc::Bare(game, p.actor), &issues);
        INFO(Joined(issues));
        REQUIRE(a);
        CHECK_FALSE(a->pieces.empty());
        CHECK(a->missing.empty());
        for (const fio::D4Slot s : a->empty)
            CHECK(s == fio::D4Slot::Helm);
        CHECK(Draws(*a, 1)); // hair
        CHECK(Draws(*a, 3)); // head

        // Each part's base bones are the body's, by hash and in order: 190 to
        // 195 by class.
        const d4::Skeleton& body = a->parts[0].appearance.skeleton;
        CHECK(body.baseBoneCount >= 190);
        for (usize part = 1; part < a->parts.size(); ++part) {
            const d4::Skeleton& own = a->parts[part].appearance.skeleton;
            const usize n = std::min<usize>(static_cast<usize>(std::max(own.baseBoneCount, 0)), body.bones.size());
            usize same = 0;
            for (usize b = 0; b < n && b < own.bones.size(); ++b)
                same += own.bones[b].hash == body.bones[b].hash;
            INFO("part " << a->parts[part].snoId);
            CHECK(same == n);
        }
    }
}

TEST_CASE("Five tier outfits per D4 class dress with every style found", "[d4][player][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;

    usize dressed = 0;
    for (const Player& p : Players(game)) {
        usize tiers = 0;
        for (const d4::ItemTier& tier : p.playerClass.tiers) {
            if (tiers == 5)
                break;
            if (tier.head < 0 && tier.torso < 0 && tier.feet < 0 && tier.hands < 0 && tier.legs < 0)
                continue;
            ++tiers;
            INFO(p.name << " tier " << tiers);
            const fio::D4PlayerDesc desc = Outfit(game, p.actor, tier);
            const auto a = fio::AssembleD4Player(game, p.actor, desc);
            REQUIRE(a);
            // Every worn slot shows a piece of its own, unless the set has
            // none at its style: then it falls back, logged as the game logs
            // it (Barbarian, Druid and Sorcerer have no style-1 helm).
            std::vector<std::string> missing;
            for (usize s = 0; s < 5; ++s) {
                const auto slot = static_cast<fio::D4Slot>(s);
                const auto item = desc.slots[s].item >= 0 ? game.item(desc.slots[s].item) : std::nullopt;
                if (!item || item->componentStyle == 0)
                    continue;
                if (!Provides(p.actor, slot, item->componentStyle)) {
                    char line[64];
                    std::snprintf(line, sizeof line, "slot:%s style:%03u", fio::D4SlotCode(slot), item->componentStyle);
                    missing.emplace_back(line);
                    continue;
                }
                INFO("slot " << fio::D4SlotCode(slot));
                CHECK(std::any_of(a->pieces.begin(), a->pieces.end(),
                                  [&](const auto& piece) { return piece.slot == static_cast<i32>(s); }));
            }
            CHECK(a->missing == missing);
            ++dressed;
        }
        CHECK(tiers == 5);
    }
    CHECK(dressed >= 50);
}

TEST_CASE("Each D4 tier's weapons find their hardpoints, drawn and sheathed", "[d4][player][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;

    usize weapons = 0;
    std::set<u32> hardpoints;
    for (const Player& p : Players(game)) {
        for (usize t = 0; t < p.playerClass.tiers.size() && t < 6; ++t) {
            for (const bool sheathed : {false, true}) {
                fio::D4PlayerDesc desc = Outfit(game, p.actor, p.playerClass.tiers[t]);
                desc.sheathed = sheathed;
                const auto a = fio::AssembleD4Player(game, p.actor, desc);
                REQUIRE(a);
                const usize hands = std::count_if(desc.arms.begin(), desc.arms.end(), [](i32 i) { return i >= 0; });
                INFO(p.name << " tier " << t << (sheathed ? " sheathed" : " drawn"));
                CHECK(a->attachments.size() == hands);
                for (const fio::D4Assembly::Attachment& at : a->attachments) {
                    CHECK(game.actor(at.actor).has_value());
                    CHECK(a->parts[0].appearance.skeleton.findHardpoint(at.hardpoint) != nullptr);
                    hardpoints.insert(at.hardpoint);
                    ++weapons;
                }
            }
        }
    }
    CHECK(weapons >= 20);
    // Hands, sheaths and a shield at least.
    CHECK(hardpoints.size() >= 6);
}

TEST_CASE("A D4 helm that hides the hair keeps the beard and the face", "[d4][player][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;

    // A male whose tiers hold a helm with hair state -1 and beard and head 0.
    const auto players = Players(game);
    const Player* who = nullptr;
    i32 helm = -1;
    for (const Player& p : players) {
        if (p.actor.gender != 0 || who)
            continue;
        const usize cls = static_cast<usize>(std::clamp(p.actor.playerClass, 0, 7));
        for (const d4::ItemTier& tier : p.playerClass.tiers) {
            const auto item = tier.head >= 0 ? game.item(tier.head) : std::nullopt;
            const auto actor = item && item->actor >= 0 ? game.actor(item->actor) : std::nullopt;
            if (!actor || !actor->item || actor->item->useClassGenderHair)
                continue;
            const d4::HairState& s = actor->item->useClassHair ? actor->item->classHair[cls] : actor->item->hairDefault;
            if (s.hair == -1 && s.beard == 0 && s.persona == 0) {
                who = &p;
                helm = tier.head;
                break;
            }
        }
    }
    REQUIRE(who);
    INFO(who->name << " helm " << helm);

    // A beard the bare actor draws.
    fio::D4PlayerDesc desc = fio::D4PlayerDesc::Bare(game, who->actor);
    bool beard = false;
    for (const sno::TocEntry& e : game.toc().entriesForGroup(sno::SnoGroup::FacialHair)) {
        desc.facialHair = e.snoId;
        const auto a = fio::AssembleD4Player(game, who->actor, desc);
        if (a && Draws(*a, 2) && Draws(*a, 1)) {
            beard = true;
            break;
        }
    }
    REQUIRE(beard);

    desc.slots[static_cast<usize>(fio::D4Slot::Helm)].item = helm;
    const auto a = fio::AssembleD4Player(game, who->actor, desc);
    REQUIRE(a);
    CHECK_FALSE(Draws(*a, 1));
    CHECK(Draws(*a, 2));
    CHECK(Draws(*a, 3));
}

TEST_CASE("A dressed D4 player loads through the adapter in its outfit", "[d4][player][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;

    const auto players = Players(game);
    REQUIRE_FALSE(players.empty());
    const Player& p = players.front();
    const auto tier = std::find_if(p.playerClass.tiers.begin(), p.playerClass.tiers.end(),
                                   [](const d4::ItemTier& t) { return t.torso >= 0 && t.dye >= 0; });
    REQUIRE(tier != p.playerClass.tiers.end());
    const fio::D4PlayerDesc outfit = Outfit(game, p.actor, *tier);
    const auto model =
        fio::D4ModelAdapter::LoadActor(in->cache->SharedGame(), p.actor.snoId, *in->cache, outfit);
    REQUIRE(model);
    CHECK(model->Dressed());
    CHECK(model->PartIds().size() > 1);
    CHECK(model->MissingComponents().empty());
    // The body's bones first, then the parts' own.
    CHECK(model->NodeCount() > model->PartAppearance(0).skeleton.baseBoneCount + 1u);
    bool dyed = false;
    for (usize g = 0; g < model->Geosets().size(); ++g)
        dyed |= model->DyeOf(g) != nullptr;
    CHECK(dyed);
    // Its weapons ride body nodes.
    REQUIRE(model->Outfit());
    CHECK(*model->Outfit() == outfit);
    CHECK(model->Attachments().size() ==
          usize(std::count_if(outfit.arms.begin(), outfit.arms.end(), [](i32 i) { return i >= 0; })));
    for (const auto& at : model->Attachments()) {
        CHECK(at.node > 0);
        CHECK(static_cast<usize>(at.node) < model->NodeCount());
    }
}

TEST_CASE("A D4 outfit is its model's own, and the install's Game is shared", "[d4][player][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;
    const auto players = Players(game);
    REQUIRE_FALSE(players.empty());
    const Player& p = players.front();
    const auto tier = std::find_if(p.playerClass.tiers.begin(), p.playerClass.tiers.end(),
                                   [](const d4::ItemTier& t) { return t.torso >= 0; });
    REQUIRE(tier != p.playerClass.tiers.end());
    const fio::D4PlayerDesc outfit = Outfit(game, p.actor, *tier);
    const auto ref = flakes::ContentRef::FromPath("base:meta\\Actor\\" + p.name + ".acr");

    // The first load of a cache wears its outfit; the next, bare, does not.
    std::shared_ptr<fio::D4ModelAdapter> dressed, bare;
    {
        // A tab's own provider: the same Game, which outlives it.
        flakes::io::FileContentProvider other;
        other.SetGame(ProductId::D4);
        other.SetInstallPath(other.GamePath(ProductId::D4));
        fio::D4AssetCache cache(&other);
        dressed = fio::D4ModelAdapter::Load(ref, cache, &outfit);
        bare = fio::D4ModelAdapter::Load(ref, cache);
        CHECK(cache.SharedGame() == in->cache->SharedGame());

        // Another provider of the same install keeps it.
        const auto before = cache.SharedGame();
        cache.SetContentProvider(&in->reader);
        CHECK_FALSE(cache.Loaded());
        CHECK(cache.SharedGame() == before);
        CHECK(cache.Loaded());
    }
    REQUIRE((dressed && bare));
    REQUIRE((dressed->Outfit() && bare->Outfit()));
    CHECK(*dressed->Outfit() == outfit);
    CHECK(*bare->Outfit() == fio::D4PlayerDesc::Bare(game, p.actor));
    CHECK(dressed->Geosets().size() != bare->Geosets().size());
    CHECK(dressed->SharedGame()->find(p.actor.snoId) != nullptr);

    // A view reads what the provider does, and says the same install.
    flakes::io::FileContentProvider third;
    third.SetGame(ProductId::Wc3);
    third.SetInstallPath("");
    const auto view = third.ViewStorage(ProductId::D4);
    REQUIRE(view.id);
    CHECK(view.id == in->reader.ViewStorage(ProductId::D4).id);
    CHECK(view.read(ref.path) == in->reader.ReadFile(ref.path));
    CHECK_FALSE(view.read("base:meta\\Actor\\no_such_actor.acr"));
    CHECK_FALSE(third.ViewStorage(ProductId::Wc3).id);
}

TEST_CASE("A picture of a D4 player reads the animation it rests in alone", "[d4][player][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    for (const Player& p : Players(*in->game)) {
        INFO(p.name);
        const auto ref = flakes::ContentRef::FromPath("base:meta\\Actor\\" + p.name + ".acr");
        const auto whole = fio::D4ModelAdapter::Load(ref, *in->cache);
        const auto still = fio::D4ModelAdapter::Load(ref, *in->cache, nullptr, /*restOnly=*/true);
        REQUIRE((whole && still && whole->Animation() && still->Animation()));
        REQUIRE(still->Animation()->Sequences().size() == 1);
        CHECK(still->RestSequence() == 0);
        // The same idle on the same body, a druid's human one included.
        CHECK(still->Animation()->ClipName(0) == whole->Animation()->ClipName(whole->RestSequence()));
        CHECK(still->Geosets().size() == whole->Geosets().size());
        CHECK(still->Particles().size() <= whole->Particles().size());
    }
}

TEST_CASE("Every bare D4 class builds and poses as the viewer does", "[d4][player][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    for (const Player& p : Players(*in->game)) {
        INFO(p.name);
        const auto model = fio::D4ModelAdapter::LoadBySno(p.actor.snoId, *in->cache);
        REQUIRE(model);
        const flakes::ModelData data = model->Build();
        if (p.name.starts_with("druid")) {
            // Human: its look's beasts and death meshes are left out, and it
            // stands in its human idle.
            usize beasts = 0, drawn = 0;
            for (usize g = 0; g < model->Geosets().size(); ++g)
                if (const auto* m = model->MaterialOf(g)) {
                    beasts += IsBeast(m->shader) || Lower(m->shader).find("deathmesh") != std::string::npos;
                    drawn += m->block.family != rp::D4Family::NotDrawn;
                }
            CHECK(beasts == 0);
            CHECK(drawn >= 8);
            REQUIRE(model->Animation());
            CHECK(Lower(model->Animation()->ClipName(model->Animation()->Rest())).find("were") == std::string::npos);
        }
        // With the models its effects read: past 256 nodes, and the hydra's
        // many sub-objects once read past its one chunk.
        for (const auto& e : model->Particles())
            if (e.desc->Meshes() && e.desc->meshSno >= 0)
                if (const auto m = fio::D4ModelAdapter::LoadBySno(e.desc->meshSno, *in->cache))
                    CHECK(m->Build().meshes.size() == m->Geosets().size());
        for (const auto& a : model->ActorPayloads())
            if (const auto m = fio::D4ModelAdapter::LoadBySno(a.snoId, *in->cache, a.lookHash))
                CHECK(m->Build().meshes.size() == m->Geosets().size());
        CHECK(data.meshes.size() == model->Geosets().size());
        CHECK(data.skeleton.nodeParents.size() == model->NodeCount());
        for (i32 s = 0; s < static_cast<i32>(std::min<usize>(data.sequences.size(), 4)); ++s) {
            flakes::ClipRef clip;
            clip.sequence = s;
            clip.timeMs = data.sequences[static_cast<usize>(s)].startMs + 100;
            const auto pose = model->Evaluate(flakes::PoseRequest::OneClip(clip));
            CHECK(pose.boneWorldMatrices.size() == model->NodeCount());
        }
    }
}

TEST_CASE("A D4 druid takes each form: its beast, its sets, no weapon", "[d4][player][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;

    std::string maleRest;
    for (const Player& p : Players(game)) {
        if (!p.name.starts_with("druid"))
            continue;
        INFO(p.name);
        REQUIRE(fio::IsD4Druid(p.actor));
        fio::D4PlayerDesc desc = fio::D4PlayerDesc::Bare(game, p.actor);
        const auto human = fio::D4ModelAdapter::LoadBySno(p.actor.snoId, *in->cache);
        REQUIRE((human && human->Animation()));
        // The female plays her own clips where the sets name one.
        const std::string rest = human->Animation()->ClipName(human->Animation()->Rest());
        if (p.actor.gender == 0)
            maleRest = rest;
        else
            CHECK(rest != maleRest);

        for (const fio::D4Form form : {fio::D4Form::Werebear, fio::D4Form::Werewolf}) {
            const std::string name = fio::D4FormName(form);
            INFO(name);
            desc.form = form;
            const auto model =
                fio::D4ModelAdapter::LoadActor(in->cache->SharedGame(), p.actor.snoId, *in->cache, desc);
            REQUIRE(model);
            CHECK(model->Form() == form);
            CHECK(model->Attachments().empty());
            usize beasts = 0;
            for (usize g = 0; g < model->Geosets().size(); ++g)
                if (const auto* m = model->MaterialOf(g)) {
                    CHECK_FALSE(Lower(m->shader).find("deathmesh") != std::string::npos);
                    if (IsBeast(m->shader)) {
                        ++beasts;
                        CHECK(m->block.family != rp::D4Family::NotDrawn);
                    }
                }
            CHECK(beasts > 0);
            REQUIRE(model->Animation());
            CHECK(Lower(model->Animation()->ClipName(model->Animation()->Rest())).find(name) != std::string::npos);
        }
    }
    CHECK_FALSE(maleRest.empty());
}

TEST_CASE("A D4 NPC opens on its first look, a component per type", "[d4][player][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;

    // Oswen's one generated look names all four types; the villager has no
    // look, so each type's first component.
    for (const char* name : {"NPC_Frac_Prologue_Oswen", "NPC_Menestad_VillagerM_NoWander"}) {
        INFO(name);
        const sno::TocEntry* e = game.find(sno::SnoGroup::Actor, name);
        REQUIRE(e);
        const auto actor = game.actor(e->snoId);
        REQUIRE(actor);
        REQUIRE(fio::IsD4Npc(*actor));
        CHECK_FALSE(fio::IsD4Dressed(*actor));
        const auto a = fio::AssembleD4Npc(game, *actor);
        REQUIRE(a);
        const auto set = game.npcComponentSet(actor->npc->componentSet);
        REQUIRE(set);
        // A part per type the look fills, each showing its component.
        std::vector<u32> chosen;
        for (usize t = 0; t < 4; ++t) {
            const u32 want = actor->npc->looks.empty()
                                 ? (set->componentIdsPerType[t].empty() ? 0u : set->componentIdsPerType[t][0])
                                 : actor->npc->looks[0].components[t];
            if (want != 0)
                chosen.push_back(want);
        }
        usize types = 0;
        for (const u32 want : chosen) {
            ++types;
            CHECK(std::any_of(a->pieces.begin(), a->pieces.end(), [&](const auto& p) {
                return SubObjectOf(*a, p).nameInfo.npcComponentNameHash == want;
            }));
        }
        CHECK(a->parts.size() == types + 1);
        // No piece of another component.
        for (const auto& p : a->pieces) {
            const d4::NameInfo& n = SubObjectOf(*a, p).nameInfo;
            if (n.type == 0)
                continue;
            CHECK(std::find(chosen.begin(), chosen.end(), n.npcComponentNameHash) != chosen.end());
        }
        const auto model = fio::D4ModelAdapter::LoadBySno(e->snoId, *in->cache);
        REQUIRE(model);
        CHECK(model->Dressed());
        CHECK_FALSE(model->Geosets().empty());
    }
}

TEST_CASE("A D4 mount wears barding in its body slot", "[d4][player][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;

    const sno::TocEntry* e = game.find(sno::SnoGroup::Actor, "Mount_White_Horse");
    REQUIRE(e);
    const auto horse = game.actor(e->snoId);
    REQUIRE(horse);
    REQUIRE(fio::IsD4Dressed(*horse));
    const auto bare = fio::AssembleD4Player(game, *horse, fio::D4PlayerDesc::Bare(game, *horse));
    REQUIRE(bare);
    CHECK_FALSE(bare->pieces.empty());
    CHECK(bare->missing.empty());

    // The first barding whose style the horse's set holds.
    i32 barding = -1;
    u32 style = 0;
    for (const sno::TocEntry& ie : game.toc().entriesForGroup(sno::SnoGroup::Item)) {
        if (ie.name.find("orse") == std::string::npos)
            continue;
        const auto item = game.item(ie.snoId);
        const auto type = item ? game.itemType(item->itemType) : std::nullopt;
        if (!type || item->componentStyle == 0 ||
            std::find(type->bodySlots.begin(), type->bodySlots.end(), 30) == type->bodySlots.end() ||
            !Provides(*horse, fio::D4Slot::MountBody, item->componentStyle))
            continue;
        barding = ie.snoId;
        style = item->componentStyle;
        break;
    }
    REQUIRE(barding >= 0);
    INFO("barding style " << style);
    fio::D4PlayerDesc desc;
    desc.slots[static_cast<usize>(fio::D4Slot::MountBody)].item = barding;
    const auto dressed = fio::AssembleD4Player(game, *horse, desc);
    REQUIRE(dressed);
    CHECK(dressed->missing.empty());
    CHECK(dressed->parts.size() > bare->parts.size());
    CHECK(std::any_of(dressed->pieces.begin(), dressed->pieces.end(), [&](const auto& p) {
        const d4::NameInfo& n = SubObjectOf(*dressed, p).nameInfo;
        return p.slot == static_cast<i32>(fio::D4Slot::MountBody) && n.style == style;
    }));
}

TEST_CASE("A D4 player's body colours are the entries it chooses", "[d4][player][persona][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;
    const auto paths = [](fio::D4ModelAdapter& m) {
        std::vector<std::string> out;
        for (const auto& t : m.GetTextures())
            out.push_back(t.sharedKey);
        return out;
    };

    std::set<i32> bases;
    const auto players = Players(game);
    for (usize i = 0; i < players.size(); ++i) {
        const Player& p = players[i];
        INFO(p.name);
        const fio::D4PlayerDesc bare = fio::D4PlayerDesc::Bare(game, p.actor);
        CHECK_FALSE(rp::BuildD4Persona(game, p.actor, bare));
        const auto worn = fio::D4ModelAdapter::LoadActor(in->cache->SharedGame(), p.actor.snoId, *in->cache, bare);
        REQUIRE(worn);
        const usize own = worn->GetTextures().size();
        CHECK(worn->SkinTextures().empty());

        // One skin of each base: its own colour for the body and for the face.
        std::set<i32> seen;
        for (usize s = 0; s < p.actor.skinColors.size(); ++s) {
            const d4::SkinColor& skin = p.actor.skinColors[s];
            if (!seen.insert(skin.base).second)
                continue;
            bases.insert(skin.base);
            fio::D4PlayerDesc d = bare;
            d.skin = static_cast<i32>(s);
            CHECK(bare.SameShape(d));
            const auto preload = worn->BodyTexturePaths(d);
            worn->SetColours(d);
            REQUIRE(worn->Persona());
            const auto& row = worn->Persona()->rows[19 - rp::D4Persona::kFirstRow];
            CHECK(row.x == skin.hue);
            CHECK(row.w == skin.darken);
            INFO("skin " << s << " base " << skin.base);
            if (skin.base == 0) {
                CHECK(worn->SkinTextures().empty());
                continue;
            }
            CHECK(worn->SkinTextures().size() >= 2);
            CHECK(worn->GetTextures().size() == own + preload.size());
            for (const auto& [from, to] : worn->SkinTextures()) {
                CHECK(static_cast<usize>(from) < own);
                CHECK(static_cast<usize>(to) >= own);
            }
        }
        worn->SetColours(bare);
        CHECK(worn->GetTextures().size() == own);
        if (i >= 2)
            continue;

        // Recoloured in place, it is the model read in those colours.
        std::vector<std::string> issues;
        const auto first = [&](sno::SnoGroup group) {
            for (const sno::TocEntry& e : game.toc().entriesForGroup(group))
                if (e.name.find("Axe_Bad") == std::string::npos)
                    return e.name;
            return std::string("none");
        };
        const auto d = fio::D4PlayerDesc::Parse(
            game, p.actor,
            "skin:20,hair_color:" + first(sno::SnoGroup::HairColor) + ",eyes:" + first(sno::SnoGroup::EyeColor) +
                ",marking:" + first(sno::SnoGroup::MarkingShape) + ",marking_color:" +
                first(sno::SnoGroup::MarkingColor) + ",makeup:" + first(sno::SnoGroup::Makeup),
            &issues);
        CHECK(Joined(issues).empty());
        worn->SetColours(d);
        const auto fresh = fio::D4ModelAdapter::LoadActor(in->cache->SharedGame(), p.actor.snoId, *in->cache, d);
        REQUIRE((fresh && fresh->Persona() && worn->Persona()));
        CHECK(paths(*fresh) == paths(*worn));
        CHECK(fresh->SkinTextures() == worn->SkinTextures());
        CHECK(fresh->PersonaTextures() == worn->PersonaTextures());
        CHECK(fresh->Persona()->lanes == worn->Persona()->lanes);
        CHECK(std::memcmp(fresh->Persona()->rows.data(), worn->Persona()->rows.data(),
                          sizeof(worn->Persona()->rows)) == 0);
    }
    CHECK(bases == std::set<i32>{0, 1, 2, 3});
}

TEST_CASE("A D4 outfit's words make it again", "[d4][player][words][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;
    const auto same = [&](const d4::Actor& actor, fio::D4PlayerDesc d) {
        std::vector<std::string> issues;
        const std::string words = d.Words(game, actor);
        INFO(words);
        const auto again = fio::D4PlayerDesc::Parse(game, actor, words, &issues);
        CHECK(Joined(issues).empty());
        // The set in hand is said as it is drawn.
        d.drawn = again.drawn;
        CHECK(d.InHand(actor) == again.InHand(actor));
        CHECK(again == d);
        // Over another outfit they change only what they say.
        fio::D4PlayerDesc over = d;
        over.sheathed = !d.sheathed;
        const auto put = fio::D4PlayerDesc::Parse(game, actor, over.sheathed ? "unsheathed" : "sheathed", &issues, &over);
        CHECK(Joined(issues).empty());
        CHECK(put.sheathed == !over.sheathed);
        CHECK(put.slots == over.slots);
    };
    for (const Player& p : Players(game)) {
        INFO(p.name);
        same(p.actor, fio::D4PlayerDesc::Bare(game, p.actor));
        for (usize t = 0; t < p.playerClass.tiers.size() && t < 4; ++t) {
            auto d = Outfit(game, p.actor, p.playerClass.tiers[t]);
            d.hideHelm = t & 1;
            d.sheathed = t & 2;
            d.skin = static_cast<i32>(t);
            same(p.actor, d);
        }
    }
}

TEST_CASE("Each D4 equipment slot hangs its item where the game does", "[d4][player][arms][install]") {
    Install* in = OpenInstall();
    if (!in)
        SKIP("no Diablo IV install found");
    REQUIRE(in->game != nullptr);
    const d4::Game& game = *in->game;
    // One item of each slot's own body slot; the set in hand and the stowed ones
    // never share a hardpoint.
    for (const Player& p : Players(game)) {
        INFO(p.name);
        fio::D4PlayerDesc d = fio::D4PlayerDesc::Bare(game, p.actor);
        const auto arms = fio::D4ArmsOf(p.actor);
        for (const fio::D4Arm arm : arms) {
            for (const sno::TocEntry& e : game.toc().entriesForGroup(sno::SnoGroup::Item)) {
                const auto item = game.item(e.snoId);
                const auto type = item && item->actor >= 0 ? game.itemType(item->itemType) : std::nullopt;
                if (!type || std::find(type->bodySlots.begin(), type->bodySlots.end(), fio::D4BodySlot(arm)) ==
                                 type->bodySlots.end())
                    continue;
                d.arms[static_cast<usize>(arm)] = e.snoId;
                break;
            }
            CHECK(d.Arm(arm) >= 0);
        }
        for (const bool sheathed : {false, true}) {
            d.sheathed = sheathed;
            const auto a = fio::AssembleD4Player(game, p.actor, d);
            REQUIRE(a);
            CHECK(a->attachments.size() == arms.size());
            for (const auto& at : a->attachments) {
                INFO(fio::D4ArmName(at.arm) << (sheathed ? " sheathed" : ""));
                CHECK(a->parts[0].appearance.skeleton.findHardpoint(at.hardpoint) != nullptr);
            }
        }
    }
}

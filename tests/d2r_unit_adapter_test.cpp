// ============================================================================
// Diablo II Resurrected units through the assembly (D2R_MODELS_PLAN.md P4).
//
// Unit files the installed game ships, put together as the viewer puts them
// together: the unit skeleton, base models, every variant of every slot at
// LOD 0, attachments grafted under their bones; then what the unit appearance
// shows of it: one variant per slot, and the layer rule after an attached
// item's layer change.
//
// `[install]`: reads the install through CASC. Without one it skips, and
// skipped is not passed. `[.d2r-sweep]` (hidden) assembles every unit file.
// ============================================================================

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "io/d2r/d2r_asset_cache.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/d2r/d2r_paths.h"
#include "io/d2r/d2r_unit_assembly.h"
#include "io/d2r/d2r_unit_layout.h"
#include "io/file_content_provider.h"
#include "renderer/profiles/diablo2r/d2r_unit_appearance.h"

#include <whiteout/models/d2r/model.h>
#include <whiteout/models/d2r/unit.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace ::whiteout;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
using ::whiteout::flakes::io::D2rAssetCache;
using ::whiteout::flakes::io::D2rModelAdapter;
using ::whiteout::flakes::io::D2rPlayerItems;
using ::whiteout::flakes::io::D2rUnitLayout;
using ::whiteout::flakes::io::FileContentProvider;
using ::whiteout::flakes::renderer::profiles::diablo2r::D2rUnitAppearance;
namespace rm = ::whiteout::flakes::renderer::model;
using Catch::Matchers::WithinAbs;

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
    REQUIRE(::whiteout::flakes::io::LooksLikeD2rUnit(*bytes));
    return ::whiteout::flakes::io::AssembleD2rUnit(path, *bytes, *install.cache, items);
}

i32 NodeNamed(const D2rModelAdapter& adapter, std::string_view name, i32 graft = -1) {
    for (usize n = 0; n < adapter.NodeCount(); ++n)
        if (adapter.NodeName(n) == name && adapter.NodeGraft(n) == graft)
            return static_cast<i32>(n);
    return -1;
}

i32 SlotNamed(const D2rUnitLayout& layout, std::string_view name) {
    for (usize s = 0; s < layout.slots.size(); ++s)
        if (layout.slots[s].name == name)
            return static_cast<i32>(s);
    return -1;
}

Vector3f Translation(const Matrix44f& m) {
    return {m.data[3][0], m.data[3][1], m.data[3][2]};
}

Matrix44f Palette(const rm::SkeletonData& skeleton, const rm::FrameState& pose, usize n) {
    return skeleton.inverseBindMatrices[n] * pose.boneWorldMatrices[n];
}

// At bind every node of the unit moves a vertex as the basis does: by the
// unit's own transform alone.
f32 WorstBindPalette(D2rModelAdapter& adapter, i32 graft) {
    const rm::SkeletonData skeleton = adapter.GetSkeleton();
    const rm::FrameState pose = adapter.Evaluate(flakes::PoseRequest{});
    const Matrix44f basis = Palette(skeleton, pose, 0);
    f32 worst = 0.0f;
    for (usize i = 1; i < static_cast<usize>(skeleton.nodeCount); ++i) {
        if (adapter.NodeGraft(i) != graft)
            continue;
        const Matrix44f p = Palette(skeleton, pose, i);
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                worst = std::max(worst, std::fabs(p.data[r][c] - basis.data[r][c]));
    }
    return worst;
}

// Geosets of @p part whose mesh is on @p layer.
std::vector<usize> GeosetsOnLayer(const D2rModelAdapter& adapter, usize part, u32 layer) {
    std::vector<usize> out;
    for (usize g = 0; g < adapter.Geosets().size(); ++g) {
        const auto& geoset = adapter.Geosets()[g];
        if (geoset.part != part)
            continue;
        const u32 renderLayer = adapter.Parts()[part].model->meshes[geoset.mesh].renderLayer;
        if (renderLayer & layer)
            out.push_back(g);
    }
    return out;
}

} // namespace

TEST_CASE("A Diablo II Resurrected unit opens without a skeleton or a model", "[d2r][install]") {
    auto install = OpenInstall();
    if (!install)
        SKIP("no Diablo II Resurrected install found");
    // The torch names a skeleton the game does not ship, the shield names none.
    const auto torch = Assemble(*install, "data/hd/objects/braziers/rogue_torch_1.json");
    REQUIRE(torch);
    CHECK(torch->GetBounds().valid);
    CHECK(torch->UnresolvedBones() == 0);
    CHECK(torch->Effects().size() == 1);
    CHECK(torch->GetSequences().size() == 1);
    const auto shield = Assemble(*install, "data/hd/items/armor/shield/_monsters/act3hire_shield.json");
    REQUIRE(shield);
    CHECK(shield->GetBounds().valid);
    // Most missiles are effects and nothing else; a view of one still frames them.
    const auto missile = Assemble(*install, "data/hd/missiles/blizzard.json");
    REQUIRE(missile);
    CHECK(missile->Effects().size() == 1);
    CHECK(missile->GetMeshes().empty());
    CHECK(missile->GetBounds().valid);
    CHECK_FALSE(Assemble(*install, "data/hd/missiles/teleport.json"));
}

TEST_CASE("Diablo II Resurrected units assemble as the unit file says", "[d2r][install]") {
    auto install = OpenInstall();
    if (!install)
        SKIP("no Diablo II Resurrected install found");

    SECTION("Fallen: one skeleton, two part slots, two attachment slots") {
        auto fallen = Assemble(*install, "data/hd/character/enemy/fallen1.json");
        REQUIRE(fallen);
        const D2rUnitLayout* layout = fallen->UnitLayout();
        REQUIRE(layout);
        usize unitBones = 0;
        for (usize n = 1; n < fallen->NodeCount(); ++n)
            unitBones += fallen->NodeGraft(n) == -1;
        CHECK(unitBones == 98);

        usize partModels = 0, attachments = 0;
        std::vector<std::string> partSlots, attachSlots;
        for (const D2rUnitLayout::Slot& slot : layout->slots) {
            for (const D2rUnitLayout::Variant& v : slot.variants) {
                REQUIRE_FALSE(v.parts.empty());
                (v.itemPath.empty() ? partModels : attachments) += 1;
            }
            (slot.attachment ? attachSlots : partSlots).push_back(slot.name);
        }
        CHECK(partModels == 3);
        CHECK(partSlots == std::vector<std::string>{"torso", "special1"});
        CHECK(attachments == 6);
        CHECK(attachSlots == std::vector<std::string>{"rhand", "shield"});
        // Every mesh bone is the unit's own.
        CHECK(fallen->BonesBoundToRoot() == 0);
        CHECK(fallen->UnresolvedBones() == 0);
        CHECK(layout->census.modelsMissing == 0);
        CHECK(layout->census.attachBonesByCase == 0);
        CHECK(layout->census.attachBonesMissing == 0);

        // §6 Q2: lit, and the first listed for an attachment.
        const auto choices = D2rUnitAppearance().ChoicesFor(*fallen);
        const i32 torso = SlotNamed(*layout, "torso"), rhand = SlotNamed(*layout, "rhand");
        const i32 shield = SlotNamed(*layout, "shield"), special = SlotNamed(*layout, "special1");
        CHECK(layout->slots[static_cast<usize>(torso)]
                  .variants[static_cast<usize>(choices.variants[torso])]
                  .name == "lit");
        CHECK(layout->slots[static_cast<usize>(special)]
                  .variants[static_cast<usize>(choices.variants[special])]
                  .name == "lit");
        CHECK(layout->slots[static_cast<usize>(rhand)]
                  .variants[static_cast<usize>(choices.variants[rhand])]
                  .name == "ssd");
        CHECK(layout->slots[static_cast<usize>(shield)]
                  .variants[static_cast<usize>(choices.variants[shield])]
                  .name == "sml");

        // The scimitar sits on the right weapon bone, as the file writes no
        // transform; the shield, whose bone is left empty, on its slot's.
        const i32 scimitar = NodeNamed(*fallen, "fallen_scimitar", 0);
        REQUIRE(scimitar > 0);
        CHECK(fallen->NodeName(static_cast<usize>(
                  fallen->GetSkeleton().nodeParents[static_cast<usize>(scimitar)])) ==
              "R_weapon_attach");
        const rm::FrameState pose = fallen->Evaluate(flakes::PoseRequest{});
        const Vector3f hand = Translation(
            pose.boneWorldMatrices[static_cast<usize>(NodeNamed(*fallen, "R_weapon_attach"))]);
        const Vector3f blade = Translation(pose.boneWorldMatrices[static_cast<usize>(scimitar)]);
        CHECK_THAT(blade.x, WithinAbs(hand.x, 1e-4));
        CHECK_THAT(blade.y, WithinAbs(hand.y, 1e-4));
        CHECK_THAT(blade.z, WithinAbs(hand.z, 1e-4));
        bool shieldOnItsBone = false;
        for (usize g = 0; g < fallen->Grafts().size(); ++g)
            shieldOnItsBone |= fallen->Grafts()[g].name == "fallen_buckler_shield" &&
                               fallen->Grafts()[g].bone == "shield_attach";
        CHECK(shieldOnItsBone);
        CHECK(WorstBindPalette(*fallen, -1) < 1e-4f);
        // Its root entity scales it: 1.2 across (Maya's x, the renderer's y),
        // 1.1 along the other two.
        const Matrix44f scale = Palette(fallen->GetSkeleton(), pose, 0);
        CHECK_THAT(scale.data[0][0], WithinAbs(1.1, 1e-5));
        CHECK_THAT(scale.data[1][1], WithinAbs(1.2, 1e-5));
        CHECK_THAT(scale.data[2][2], WithinAbs(1.1, 1e-5));

        // One variant per slot draws; the rest are held back.
        D2rUnitAppearance appearance;
        REQUIRE(appearance.Apply(*fallen));
        const auto hidden = fallen->GeosetHidden();
        REQUIRE(hidden.size() == fallen->Geosets().size());
        for (usize g = 0; g < hidden.size(); ++g) {
            const auto& part = layout->parts[fallen->Geosets()[g].part];
            if (part.slot < 0)
                continue;
            if (part.variant != choices.variants[static_cast<usize>(part.slot)])
                CHECK(hidden[g] == 1);
        }
        // "none" empties an attachment slot, and only an attachment slot.
        appearance.SetVariant(*fallen, static_cast<u32>(rhand), D2rUnitAppearance::kNone);
        appearance.SetVariant(*fallen, static_cast<u32>(torso), D2rUnitAppearance::kNone);
        const auto after = appearance.ChoicesFor(*fallen);
        CHECK(after.variants[rhand] == D2rUnitAppearance::kNone);
        CHECK(after.variants[torso] == choices.variants[torso]);
        // What is shown frames the view: the club and the axe are not in it.
        const auto all = fallen->GetBounds();
        REQUIRE(all.valid);
        CHECK(all.max.z > 3.0f);

        // Its skill clip spawns its burst 10 ms in (`combined.timelines`): an
        // effect that waits for the event, fired once a play passes it.
        i32 burst = -1;
        for (usize e = 0; e < fallen->Effects().size(); ++e)
            if (fallen->Effects()[e].path.ends_with("vfx_fallen_skill1.particles"))
                burst = static_cast<i32>(e);
        REQUIRE(burst >= 0);
        const auto& fx = fallen->Effects()[static_cast<usize>(burst)];
        CHECK(fx.eventMs == 10);
        CHECK_FALSE(fx.follows);
        i32 skill = -1;
        const auto sequences = fallen->GetSequences();
        for (usize s = 0; s < sequences.size(); ++s)
            if (sequences[s].name == "Skill1")
                skill = static_cast<i32>(s);
        REQUIRE(skill >= 0);
        const auto triggerAt = [&](i32 elapsedMs) {
            flakes::PoseRequest req;
            flakes::ClipRef clip;
            clip.sequence = skill;
            clip.timeMs = elapsedMs;
            clip.elapsedMs = elapsedMs;
            req.clips = std::span<const flakes::ClipRef>(&clip, 1);
            const rm::FrameState state = fallen->Evaluate(req);
            for (const auto& cs : state.cornStates)
                if (cs.emitterId == burst)
                    return cs.trigger;
            return ~0u;
        };
        CHECK(triggerAt(5) == 0);
        CHECK(triggerAt(20) == 1);
        // A clip's length on: the loop came round.
        const i32 period = sequences[static_cast<usize>(skill)].endMs - sequences[static_cast<usize>(skill)].startMs;
        CHECK(triggerAt(period + 20) == 2);
        const auto inits = fallen->GetCornEmitterInits();
        CHECK(inits[static_cast<usize>(burst)].triggered);
    }

    SECTION("The Barbarian: a base head, six slots of three, and a head item's layer change") {
        auto barbarian = Assemble(*install, "data/hd/character/player/barbarian.json");
        REQUIRE(barbarian);
        const D2rUnitLayout* layout = barbarian->UnitLayout();
        REQUIRE(layout);
        REQUIRE(layout->playerClass);
        CHECK(*layout->playerClass == static_cast<i32>(models::d2r::PlayerClass::Barbarian));
        usize base = 0, head = ~usize{0};
        for (usize p = 0; p < layout->parts.size(); ++p) {
            if (layout->parts[p].kind != D2rUnitLayout::PartKind::Base)
                continue;
            ++base;
            head = p;
        }
        CHECK(base == 1);
        REQUIRE(layout->slots.size() == 6);
        for (const D2rUnitLayout::Slot& slot : layout->slots) {
            INFO(slot.name);
            CHECK_FALSE(slot.attachment);
            REQUIRE(slot.variants.size() == 3);
            CHECK(slot.variants[0].name == "lit");
            CHECK(slot.variants[1].name == "med");
            CHECK(slot.variants[2].name == "hvy");
        }
        CHECK(barbarian->UnresolvedBones() == 0);
        CHECK(layout->parts[head].visibleLayers == 33);
        // The hair: the head's meshes on layer 32.
        const std::vector<usize> hair = GeosetsOnLayer(*barbarian, head, 32);
        REQUIRE_FALSE(hair.empty());

        D2rUnitAppearance appearance;
        REQUIRE(appearance.Apply(*barbarian));
        for (const usize g : hair)
            CHECK(barbarian->GeosetHidden()[g] == 0);

        // A circlet changes nothing for him (32 hidden, 32 shown); a great
        // helm hides the hair (32 hidden, 128 shown).
        const auto withHead = [&](const char* item) {
            auto unit = Assemble(*install, "data/hd/character/player/barbarian.json", {{0, item}});
            REQUIRE(unit);
            REQUIRE(unit->UnitLayout()->playerItems.count(0));
            REQUIRE(appearance.Apply(*unit));
            usize shown = 0;
            for (const usize g : GeosetsOnLayer(*unit, head, 32))
                shown += unit->GeosetHidden()[g] == 0;
            // The item rides the helmet bone, at the unit's own placement for
            // the head where the item has none for his class.
            usize itemGeosets = 0;
            for (usize g = 0; g < unit->Geosets().size(); ++g)
                itemGeosets += unit->UnitLayout()->parts[unit->Geosets()[g].part].location == 0 &&
                               unit->GeosetHidden()[g] == 0;
            CHECK(itemGeosets > 0);
            CHECK(unit->Grafts().back().bone == "helmet");
            return shown;
        };
        CHECK(withHead("data/hd/items/armor/circlet/circlet.json") == hair.size());
        CHECK(withHead("data/hd/items/armor/helmet/great_helm.json") == 0);
    }

    SECTION("The Paladin's Holy Shield is a shield variant he does not wear until chosen") {
        auto paladin = Assemble(*install, "data/hd/character/player/paladin.json");
        REQUIRE(paladin);
        const D2rUnitLayout* layout = paladin->UnitLayout();
        REQUIRE(layout);
        const i32 shield = SlotNamed(*layout, "shield");
        REQUIRE(shield >= 0);
        const D2rUnitLayout::Slot& slot = layout->slots[static_cast<usize>(shield)];
        REQUIRE(slot.variants.size() == 1);
        CHECK(slot.variants[0].name == "hsh");
        CHECK(slot.variants[0].parts.empty());
        REQUIRE(slot.variants[0].effects.size() == 1);
        const u32 fx = slot.variants[0].effects[0];
        CHECK(paladin->Effects()[fx].path.find("fx_holyshield") != std::string::npos);
        // Nothing equipped: the classic game's empty shield.
        CHECK(slot.defaultVariant == -1);
        CHECK(slot.canBeEmpty);

        D2rUnitAppearance appearance;
        REQUIRE(appearance.Apply(*paladin));
        CHECK(appearance.EffectVisibility(*paladin, appearance.ChoicesFor(*paladin))[fx] == 1);
        appearance.SetVariant(*paladin, static_cast<u32>(shield), 0);
        CHECK(appearance.EffectVisibility(*paladin, appearance.ChoicesFor(*paladin))[fx] == 0);
    }

    SECTION("A monster's variant effects play with their variant alone") {
        auto mage = Assemble(*install, "data/hd/character/enemy/necromage.json");
        REQUIRE(mage);
        const D2rUnitLayout* layout = mage->UnitLayout();
        REQUIRE(layout);
        const i32 s = SlotNamed(*layout, "special4");
        REQUIRE(s >= 0);
        const D2rUnitLayout::Slot& slot = layout->slots[static_cast<usize>(s)];
        REQUIRE(slot.variants.size() == 4);
        // A monster still wears its first.
        CHECK(slot.defaultVariant == 0);
        D2rUnitAppearance appearance;
        const auto hidden = appearance.EffectVisibility(*mage, appearance.ChoicesFor(*mage));
        for (usize v = 0; v < slot.variants.size(); ++v) {
            INFO(slot.variants[v].name);
            REQUIRE_FALSE(slot.variants[v].effects.empty());
            for (const u32 fx : slot.variants[v].effects)
                CHECK(hidden[fx] == (v == 0 ? 0 : 1));
        }
    }

    SECTION("A monster name draws through monsters.json") {
        const auto unit = ::whiteout::flakes::io::D2rUnitForMonster(*install->cache, "fallen3");
        REQUIRE(unit);
        CHECK(*unit == "data/hd/character/enemy/fallen1.json");
        CHECK_FALSE(::whiteout::flakes::io::D2rUnitForMonster(*install->cache, "no_such_monster"));
    }

    SECTION("The item browser's files are the item unit files") {
        const auto items = ::whiteout::flakes::io::D2rItemUnitPaths(
            install->reader.ListFiles("data/hd/items", true));
        CHECK(items.size() == 508);
        CHECK(std::binary_search(items.begin(), items.end(),
                                 "data/hd/items/armor/helmet/great_helm.json"));
        CHECK(std::binary_search(items.begin(), items.end(),
                                 "data/hd/items/armor/shield/_monsters/fallen_small_shield.json"));
    }
}

TEST_CASE("Every Diablo II Resurrected unit assembles", "[d2r][install][.d2r-sweep]") {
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
    CHECK(units.size() == 283);

    usize drawable = 0, nothing = 0, geosets = 0, grafts = 0;
    u32 toRoot = 0, unresolved = 0, byCase = 0, missingBones = 0, missingModels = 0,
        missingItems = 0;
    std::vector<std::string> notDrawn, unresolvedUnits;
    D2rUnitAppearance appearance;
    for (const std::string& path : units) {
        auto unit = Assemble(*install, path);
        if (!unit) {
            ++nothing;
            notDrawn.push_back(path.substr(path.rfind('/') + 1));
            continue;
        }
        ++drawable;
        geosets += unit->Geosets().size();
        grafts += unit->Grafts().size();
        toRoot += unit->BonesBoundToRoot();
        unresolved += unit->UnresolvedBones();
        if (unit->UnresolvedBones())
            unresolvedUnits.push_back(path);
        const D2rUnitLayout::Census& census = unit->UnitLayout()->census;
        byCase += census.attachBonesByCase;
        missingBones += census.attachBonesMissing;
        missingModels += census.modelsMissing;
        missingItems += census.itemsMissing;
        INFO(path);
        CHECK(appearance.Apply(*unit));
        CHECK(unit->GetBounds().valid);
    }
    std::string names;
    for (const std::string& n : notDrawn)
        names += n + " ";
    WARN("units " << units.size() << ": drawable " << drawable << ", nothing to draw " << nothing
                  << " (" << names << ")\ngeosets " << geosets << ", grafts " << grafts
                  << "\nmesh bones bound to root " << toRoot << ", unresolved " << unresolved
                  << "\nattach bones by case " << byCase << ", missing " << missingBones
                  << "\nnot shipped: models " << missingModels << ", items " << missingItems);
    for (const std::string& u : unresolvedUnits)
        UNSCOPED_INFO("unresolved bones in " << u);
    CHECK(drawable == 260);
    CHECK(nothing == 23);
    CHECK(unresolved == 0);

    // Every item the browser offers reads as a unit file.
    usize items = 0;
    for (const std::string& path : ::whiteout::flakes::io::D2rItemUnitPaths(
             install->reader.ListFiles("data/hd/items", true))) {
        INFO(path);
        CHECK(install->cache->Unit(path));
        ++items;
    }
    CHECK(items == 508);
}

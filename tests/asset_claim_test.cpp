// A reference to an asset slot goes with its owner (asset_claim.h): a claim is
// one reference, dropped once, and good past its manager; and a scene that is
// closed gives back everything its actors, attachments, spawns, splats and
// layers held.

#include "numbering_device.h"

#include "renderer/assets/asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/effects/splat_service.h"
#include "renderer/effects/spn_spawner.h"
#include "renderer/model/actor_manager.h"
#include "renderer/profiles/wow/wow_zone_light.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/event_data.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer;
using assets::AssetClaim;
using assets::AssetKind;
using assets::kSoleSubKind;
using whiteout::flakes::tests::NumberingDevice;

TEST_CASE("a claim is one reference, let go once", "[assets]") {
    NumberingDevice device;
    assets::TextureAssetManager textures(device);
    auto manager = std::make_unique<assets::AssetManager>(textures);
    const auto live = [&] { return manager->GetStats().liveSlots; };
    const auto take = [&](const char* path) { return manager->Acquire(AssetKind::Texture, kSoleSubKind, path); };

    CHECK_FALSE(take(""));
    AssetClaim a = take("a.blp");
    REQUIRE(a);
    {
        const AssetClaim same = take("a.blp");
        CHECK(same.Slot() == a.Slot());
        CHECK(live() == 1);
    }
    CHECK(live() == 1);

    AssetClaim b = std::move(a);
    CHECK_FALSE(a);
    CHECK(live() == 1);
    b = take("b.blp"); // lets go of a.blp
    CHECK(live() == 1);
    b.Drop();
    b.Drop();
    CHECK(live() == 0);

    // A bundle's references are claims too.
    {
        const std::vector<ContentRef> refs{ContentRef::FromPath("c.blp"), ContentRef::FromPath("d.blp"),
                                           ContentRef::FromPath("c.blp")};
        const assets::AssetPreload bundle = manager->Preload(AssetKind::Texture, kSoleSubKind, refs);
        CHECK(bundle.Count() == 2);
        CHECK(live() == 2);
    }
    CHECK(live() == 0);
    CHECK(manager->GetStats().totalAcquires == manager->GetStats().totalReleases);

    // What a slot depends on goes with it.
    AssetClaim parent = manager->Acquire(AssetKind::Effect, kSoleSubKind, "e.pkb");
    manager->AcquireDependency(parent.Slot(), AssetKind::Texture, kSoleSubKind, ContentRef::FromPath("e.blp"));
    CHECK(live() == 2);
    parent.Drop();
    CHECK(live() == 0);

    // The device went down, and the manager with it.
    AssetClaim late = take("late.blp");
    manager.reset();
    late.Drop();
    CHECK_FALSE(late);
}

TEST_CASE("a closed scene gives back every asset it held", "[assets]") {
    NumberingDevice device;
    SceneManager first;
    RenderService service(first);
    service.CreateDeviceAssetManagers(device);
    const auto live = [&] { return service.Assets().GetStats().liveSlots; };
    const auto take = [&](AssetKind kind, const std::string& path) {
        return service.Assets().Acquire(kind, kSoleSubKind, path);
    };
    const usize before = live();

    for (u32 round = 0; round < 3; ++round) {
        const SceneId id = service.CreateScene();
        SceneManager& scene = service.SceneAt(id);
        service.SetActiveScene(id);
        for (u32 a = 1; a <= 3; ++a) {
            model::Actor* actor = scene.Actors().Spawn(a);
            const std::string name = std::to_string(a);
            for (const char* part : {"hand", "head"}) {
                model::Actor::AttachmentSlot slot;
                slot.asset = take(AssetKind::Model, part + name + ".mdx");
                actor->attachmentSlots.push_back(std::move(slot));
            }
            actor->assetClaims.push_back(take(AssetKind::Effect, name + ".pkb"));
            actor->assetClaims.push_back(take(AssetKind::Texture, "shared.blp"));
            actor->render.textures = service.Textures().CreateModelScope(&service.Assets());
            actor->render.textures->BindSlot(0, take(AssetKind::Texture, name + ".blp"), 0);
            // Bound again to the same texture, as a restyle does.
            actor->render.textures->BindSlot(0, take(AssetKind::Texture, name + ".blp"), 0);
        }
        service.Spn().Spawn(1, "spawned.mdx", Matrix44f::identity(), 0);
        io::SplEntry splat;
        splat.file = "splat.blp";
        splat.lifespan = 5.0f;
        service.Splats().SpawnSpl(splat, {0, 0, 0}, {1, 0, 0}, {0, 1, 0});
        CHECK(live() == before + 3 * 4 + 3);

        service.DestroyScene(id);
        CHECK(live() == before);
    }
    CHECK(service.Assets().GetStats().totalAcquires - service.Assets().GetStats().totalReleases == before);
}

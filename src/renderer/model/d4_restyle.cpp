// A dressed Diablo IV actor in another outfit, in place. Its colours are rows
// and textures of the surfaces it has. Anything else is another assembly (other
// parts, another skeleton), so the actor is spawned again under its handle;
// read first and swapped once its textures are there, it never shows a piece
// without them.

#include "renderer/model/d4_restyle.h"

#include "io/d4/d4_animation.h"
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_player.h"
#include "renderer/assets/asset_manager.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/game.h>

#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::model {

namespace {

// The textures @p outfit's body adds to @p worn's.
std::vector<ContentRef> BodyTextures(const io::D4ModelAdapter& worn, const io::D4PlayerDesc& outfit) {
    std::vector<ContentRef> refs;
    for (const std::string& path : worn.BodyTexturePaths(outfit))
        refs.push_back(ContentRef::FromPath(path));
    return refs;
}

} // namespace

std::unique_ptr<D4Restyle> ModelLoader::PrepareD4Restyle(u32 handle, const io::D4PlayerDesc& outfit,
                                                         std::unique_ptr<D4Restyle> pending, i32 actorSno) {
    const auto worn = D4AdapterOf(handle);
    if (!worn || worn->ActorId() < 0)
        return nullptr;
    const i32 wanted = actorSno < 0 ? worn->ActorId() : actorSno;
    const auto differsInColours = [&](const io::D4ModelAdapter& from) {
        return from.ActorId() == wanted && from.Outfit() && from.Outfit()->SameShape(outfit);
    };
    auto next = std::make_unique<D4Restyle>();
    const auto preload = [&](std::span<const ContentRef> refs) {
        next->textures = std::make_shared<const assets::AssetPreload>(
            rs_.Assets().Preload(assets::AssetKind::Texture, assets::kSoleSubKind, refs));
    };
    if (differsInColours(*worn)) {
        next->colours = std::make_shared<const io::D4PlayerDesc>(outfit);
        preload(BodyTextures(*worn, outfit));
        return next;
    }
    // The model already on its way takes a change of colours too.
    if (pending && pending->adapter && differsInColours(*pending->adapter)) {
        next->adapter = std::move(pending->adapter);
        next->adapter->SetColours(outfit);
    } else {
        next->adapter = io::D4ModelAdapter::LoadActor(worn->SharedGame(), wanted, D4Cache(), outfit);
    }
    if (!next->adapter)
        return nullptr;
    next->data = std::make_shared<const ModelData>(next->adapter->Build());

    std::vector<ContentRef> refs;
    const auto add = [&refs](io::D4ModelAdapter& adapter) {
        for (const TextureData& tex : adapter.GetTextures())
            if (!tex.sharedKey.empty())
                refs.push_back(ContentRef::FromPath(tex.sharedKey));
    };
    add(*next->adapter);
    for (const io::D4ModelAdapter::Attachment& at : next->adapter->Attachments())
        if (const D4ParticleModel* weapon = ResolveD4ParticleModel(at.actor); weapon && weapon->adapter)
            add(*weapon->adapter);
    preload(refs);
    return next;
}

bool ModelLoader::D4RestyleReady(const D4Restyle& next) const {
    using FetchState = assets::AssetManager::FetchState;
    for (const ContentRef& ref : next.textures->Refs()) {
        const FetchState state = rs_.Assets().FetchStateOf(assets::AssetKind::Texture, ref.path);
        if (state != FetchState::Loaded && state != FetchState::Missing)
            return false;
    }
    return true;
}

Actor* ModelLoader::ApplyD4Restyle(u32 handle, D4Restyle& next) {
    Actor* old = rs_.Scene().Actors().Find(handle);
    if (old && next.colours) {
        const auto worn = D4AdapterOf(handle);
        auto* table = core::SurfaceTableCast<profiles::diablo4::D4SurfaceTable>(old->render.surfaceTable.get());
        if (!worn || !table)
            return nullptr;
        worn->SetColours(*next.colours);
        profiles::diablo4::RefreshD4Colours(*table, *worn);
        StageTextures(*old, worn->GetTextures());
        old->render.stagedDirty = true;
        return old;
    }
    if (!old || !next.adapter || !next.data)
        return nullptr;
    // The choices a host made on the clip list, before the spawn binds it.
    if (const auto worn = D4AdapterOf(handle); worn && worn->Animation() && next.adapter->Animation())
        next.adapter->Animation()->TakeChoices(*worn->Animation());

    const bool ragdoll = D4Ragdoll(handle);
    const Matrix44f world = old->worldTransform;
    const animation::AnimationDriver driver = std::move(old->animation);
    const Actor::Cursor cursor = old->cursor;
    const f32 speed = old->playbackSpeed;
    const bool ignoreNonLooping = old->ignoreNonLooping;
    const bool restPose = old->restPose;
    const i32 lodPin = old->lodPin;
    const u32 teamColor = old->teamColor;
    const auto globalClock = old->globalClockMs;

    DestroyActor(handle);
    const std::shared_ptr<IModelSource> source = next.adapter;
    Actor* actor = SpawnUnitFromData(source, *next.data, world, handle, nullptr);
    if (!actor)
        return nullptr;
    actor->cursor = cursor;
    actor->playbackSpeed = speed;
    actor->ignoreNonLooping = ignoreNonLooping;
    actor->restPose = restPose;
    actor->lodPin = lodPin;
    actor->teamColor = teamColor;
    actor->globalClockMs = globalClock;
    actor->animation.TakeOver(driver, cursor.actorTimeMs);
    FinishNativeActor(*actor, source);
    // Its weapons now: the ticker's own call may be past for this frame.
    SpawnPendingD4Attachments();
    actor = rs_.Scene().Actors().Find(handle);
    if (ragdoll)
        SetD4Ragdoll(handle, true);
    return actor;
}

} // namespace whiteout::flakes::renderer::model

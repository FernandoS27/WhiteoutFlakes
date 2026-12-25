// An actor's model changed in place, for every game whose outfit is another
// assembly: spawned again under its handle, it goes on where it was.

#include "renderer/assets/asset_manager.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"

#include <utility>

namespace whiteout::flakes::renderer::model {

bool ModelLoader::PreloadLanded(const assets::AssetPreload& textures) const {
    using FetchState = assets::AssetManager::FetchState;
    for (const ContentRef& ref : textures.Refs()) {
        const FetchState state = rs_.Assets().FetchStateOf(assets::AssetKind::Texture, ref);
        if (state != FetchState::Loaded && state != FetchState::Missing)
            return false;
    }
    return true;
}

Actor* ModelLoader::ReplaceActor(u32 handle, const std::shared_ptr<IModelSource>& source, const ModelData& data) {
    Actor* old = rs_.Scene().Actors().Find(handle);
    if (!old)
        return nullptr;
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
    Actor* actor = SpawnUnitFromData(source, data, world, handle, nullptr);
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
    return actor;
}

} // namespace whiteout::flakes::renderer::model

#include "mcp/agent_scene.h"

#include "documents/document.h"
#include "edit/edit_session.h"
#include "edit/profile_edits.h"
#include "io/wem/wem_import.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"

#include <algorithm>

namespace whiteout::flakes::mcp {

AgentScene::AgentScene(renderer::RenderService& service) : service_(service) {}

AgentScene::~AgentScene() = default;

bool AgentScene::Spawn(const Document& document, const edit::EditSession& session, wem::Document copy) {
    if (!scene_) {
        scene_ = service_.CreateScene();
        renderer::SceneManager& scene = service_.SceneAt(scene_);
        // The document's provider: every path resolves as it does for the
        // model, and no second storage opens.
        scene.SetContentProvider(document.provider);
        service_.SetActiveScene(scene_);
        service_.EnsureWc3GameData();
    }
    renderer::SceneManager& scene = service_.SceneAt(scene_);
    const renderer::SceneManager& source = service_.SceneAt(document.scene);
    const wem::ProfileId drawn = session.DrawnProfile();
    scene.SetRenderMode(wem::IsWc3Hd(drawn) ? RenderMode::HD : RenderMode::SD);
    scene.SetArtTier(source.EffectiveArtTier());
    if (const std::optional<bool> sdHdr = source.SceneHdrInSdOverride())
        scene.SetSceneHdrInSdOverride(*sdHdr);
    service_.SetActiveScene(scene_);
    service_.Loader().RequestClearAll();
    actor_ = 0;
    io::WemDocument staged;
    staged.document = std::move(copy);
    staged.name = "agent";
    if (!edit::StageDrawnSet(staged.document, session.Profile()))
        return false;
    renderer::model::Actor* actor =
        service_.Loader().SpawnWemDocument(staged, drawn, Matrix44f::identity(), io::WemMdxOptions{}, /*oneSet=*/false);
    if (!actor)
        return false;
    actor_ = actor->handle;
    // A picture of a pose plays nothing: no event fires in this scene, the
    // spawn's own first frame included.
    actor->events.Seek();
    // Its uploads first, as the harness settles a spawn: the bone palette is
    // made there, and a tick without it leaves the first tile unposed.
    service_.PumpAssetsViaProvider();
    service_.Loader().CommitPendingUploads();
    // One tick before any pose: a fresh actor's first frame binds what its
    // pose is written through, and a pose set before it never reaches the skin.
    scene.Update(0.0f);
    service_.Ticker().Tick(scene, 0.0f);
    return true;
}

void AgentScene::Pose(const std::string& sequence, i32 ms, std::span<const NodeOverride> overrides) {
    if (!scene_ || !actor_)
        return;
    renderer::SceneManager& scene = service_.SceneAt(scene_);
    renderer::model::Actor* actor = scene.Actors().Find(actor_);
    if (!actor)
        return;
    i32 index = -1;
    const auto sequences = actor->animation.Sequences();
    for (usize i = 0; i < sequences.size() && !sequence.empty(); ++i)
        if (sequences[i].name == sequence)
            index = static_cast<i32>(i);
    actor->playbackSpeed = 0.0f;
    actor->restPose = index < 0;
    actor->events.Seek();
    // The global loops at the clip's own time, as `pose_query` reads them; and
    // a video layer, which plays on the scene's clock, with them.
    actor->globalClockMs = (std::max)(ms, 0);
    scene.SetAnimationTime((std::max)(ms, 0));
    if (index >= 0) {
        // As the export's guard scrubs: re-based on a stopped clock, then the
        // primary play set to the frame -- on the model's timeline, where a
        // sequence starts after the ones before it.
        const i32 at = sequences[static_cast<usize>(index)].startMs + ms;
        actor->cursor.actorTimeMs = 0;
        actor->animation.CutToSequenceIndex(index);
        actor->animation.Playlist().Restart(0);
        actor->animation.Advance(0, actor->ignoreNonLooping);
        actor->animation.Playlist().SetPrimaryTimeMs(at, 0, sequences);
        // Latched now, as `edit::PoseActorAt` does, not on the next step.
        actor->animation.Advance(0, actor->ignoreNonLooping);
        actor->animation.SetTimeMs(at);
    }
    actor->hostOverrides.assign(overrides.begin(), overrides.end());
    service_.SetActiveScene(scene_);
    scene.Update(0.0f);
    service_.Ticker().Tick(scene, 0.0f);
}

void AgentScene::Release() {
    if (scene_)
        service_.DestroyScene(scene_);
    scene_ = 0;
    actor_ = 0;
}

} // namespace whiteout::flakes::mcp

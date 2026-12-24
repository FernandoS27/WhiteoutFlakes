#include "edit/host/off_frame_host.h"

#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "documents/workspace_traits.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/host/edit_document_impl.h"
#include "edit/host/host_shared.h"
#include "edit/timeline_state.h"
#include "export/pose_stage_physics.h"
#include "io/load_task.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"

#include <whiteout/models/wem/anim/stage_bake.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace model = renderer::model;

namespace {

/// What a copy staged from @p state now would be made from.
OffFrameHost::From StagedFrom(const DocumentState& state, const BuildView& view) {
    const edit::EditSession& session = *state.edit;
    OffFrameHost::From from;
    from.session = session.Serial();
    from.generation = session.Generation();
    from.profile = session.Profile();
    from.level = state.lodPreview;
    from.preview = view.preview;
    from.clay = view.clay;
    from.game = session.Timeline().gamePreview;
    return from;
}

} // namespace

bool BakesStages(const DocumentState& state) {
    return state.mode != ViewerMode::Edit || TraitsOf(state.workspace).bakesStages;
}

bool PlaysStages(const DocumentState& state) {
    if (!state.edit || state.edit->ModelIndex() >= state.edit->Document().models.size())
        return false;
    const std::vector<wem::PoseStage>& stages = state.edit->Document().models[state.edit->ModelIndex()].poseStages;
    return std::any_of(stages.begin(), stages.end(), [](const wem::PoseStage& s) { return s.enabled; });
}

std::shared_ptr<const wem::Document> EditService::KeptBake(const DocumentState& state) const {
    const std::shared_ptr<const OffFrameHost::Bake>& kept = impl_->offFrame->kept;
    if (!kept || kept->from != StagedFrom(state, impl_->HostOf(state.workspace).Builds(state)))
        return nullptr;
    return {kept, kept->document.get()};
}

bool EditService::AwaitBake(Document& doc) {
    DocumentState& state = doc.state;
    OffFrameHost& host = *impl_->offFrame;
    host.waited = false;
    // An open gesture writes the document without moving its generation.
    if (!BakesStages(state) || !PlaysStages(state) || !playback_.FocusActor() || state.edit->HasLive())
        return false;
    const auto wanted = [&] { return StagedFrom(state, impl_->HostOf(state.workspace).Builds(state)); };
    if (host.kept && host.kept->from == wanted())
        return false;
    if (host.baking) {
        const std::shared_ptr<OffFrameHost::Bake> bake = host.baking;
        const bool same = bake->from == wanted();
        if (!bake->done) {
            // For good: it may have stopped half way by the time it is asked for again.
            if (!same)
                bake->unwanted = true;
            return true;
        }
        host.baking.reset();
        // One that could not be made is the rebuild's to make, and to say why.
        if (same && !bake->ok && !bake->unwanted)
            return false;
        if (same && bake->ok) {
            if (!bake->said.empty())
                std::fprintf(stderr, "[wem] the pose stages baked: %zu diagnostic(s)\n%s", bake->said.size(),
                             io::DescribeWemDiagnostics(bake->said).c_str());
            host.kept = bake;
            host.waited = true;
            return false;
        }
    }
    // Staged as the rebuild stages it, which stamps what the actor is built
    // with: nothing is built yet.
    const bool clay = state.builtClay;
    const u32 preview = state.workshop->builtPreview;
    const i32 previewSequence = state.workshop->previewSequence;
    io::WemDocument staged;
    const bool copied = StageCopy(state, staged);
    state.builtClay = clay;
    state.workshop->builtPreview = preview;
    state.workshop->previewSequence = previewSequence;
    if (!copied)
        return false;
    auto bake = std::make_shared<OffFrameHost::Bake>();
    bake->from = wanted();
    bake->document = std::make_shared<wem::Document>(std::move(staged.document));
    host.baking = bake;
    const std::string title = i18n::tr("stages.preparing");
    tasks_.Run(
        title,
        [bake, title, drawn = state.edit->DrawnProfile()](io::ProgressMonitor& monitor) {
            monitor.Begin(title, 1);
            wem::StageBakeWatch watch;
            watch.progress = [&monitor](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
            };
            watch.cancelled = [&] { return bake->unwanted || monitor.Cancelled(); };
            StagePhysics physics;
            const wem::StageHooks hooks = physics.Hooks();
            wem::BakeStages(*bake->document, drawn, &hooks, bake->said, &watch);
            return io::TaskResult::Ok();
        },
        [bake](const io::TaskOutcome& outcome) {
            bake->done = true;
            bake->ok = outcome.ok && !outcome.cancelled && !bake->unwanted;
        },
        /*cancellable=*/true, /*modal=*/false);
    return true;
}

void EditService::DropBakes() {
    OffFrameHost& host = *impl_->offFrame;
    if (!host.kept && !host.baking)
        return;
    const auto open = [&](u64 session) {
        for (i32 i = 0; i < documents_.Count(); ++i)
            if (const Document* doc = documents_.At(i); doc && doc->state.edit && doc->state.edit->Serial() == session)
                return true;
        return false;
    };
    if (host.kept && !open(host.kept->from.session))
        host.kept.reset();
    if (host.baking && !open(host.baking->from.session)) {
        host.baking->unwanted = true;
        if (host.baking->done)
            host.baking.reset();
    }
}

std::optional<edit::PoseTime> EditService::PlayingAt(const DocumentState& state) const {
    const model::Actor* actor = playback_.FocusActor();
    if (!actor || actor->animation.ActiveSequenceIndex() < 0)
        return std::nullopt;
    return ActorTime(state, *actor);
}

void EditService::PlayOn(const DocumentState& state, const edit::PoseTime& at) {
    model::Actor* actor = playback_.FocusActor();
    // Another animation is another moment.
    if (!actor || at.clip == wem::kInvalidIndex || ActorTime(state, *actor).clip != at.clip)
        return;
    const std::vector<SequenceInfo> sequences = actor->animation.Sequences();
    const i32 sequence = actor->animation.ActiveSequenceIndex();
    if (sequence < 0 || sequence >= static_cast<i32>(sequences.size()))
        return;
    const i32 now = service_.Scene().GetAnimationTime() - actor->animation.BirthTimeMs();
    actor->animation.Advance(now, actor->ignoreNonLooping);
    actor->animation.Playlist().SetPrimaryTimeMs(
        sequences[static_cast<usize>(sequence)].startMs + static_cast<i32>(at.ms), now, sequences);
    actor->animation.Advance(now, actor->ignoreNonLooping);
    // A jump, not a play: what it passes over stays unfired.
    actor->events.Seek();
}

bool EditService::StartOffFrame(Document& doc, bool forced) {
    DocumentState& state = doc.state;
    edit::EditSession* session = state.edit.get();
    // One at a time: until it lands or is dropped, the actor on screen plays on.
    if (impl_->offFrame->build)
        return true;
    // An actor to keep drawing, as the file it was drawn as; no gesture whose
    // live writes are its; edits that have not outrun the last two builds.
    const wem::ProfileId drawn = session ? session->DrawnProfile() : wem::ProfileId::Count;
    if (!session || !playback_.FocusActor() || session->HasLive() || impl_->offFrame->dropped >= 2 ||
        edit::DrawnProfile(session->BuiltProfile()) != drawn)
        return false;
    if (!edit::ConvertsOffFrame(drawn))
        return false;
    const auto started = std::chrono::steady_clock::now();
    service_.SetActiveScene(doc.scene);
    auto staged = std::make_shared<io::WemDocument>();
    io::WemMdxOptions mdx;
    StagePhysics physics;
    const wem::StageHooks hooks = physics.Hooks();
    if (!StageBuild(state, *staged, mdx, hooks))
        return false;
    // What reads through the provider as it converts (a Generic document's
    // derived maps), or steps physics (a pose stage not baked yet), stays on
    // the frame.
    const bool baking = mdx.bakeStages && !mdx.baked && std::any_of(staged->document.models.begin(), staged->document.models.end(),
                                                      [](const wem::Model& model) {
                                                          return std::any_of(model.poseStages.begin(),
                                                                             model.poseStages.end(),
                                                                             [](const wem::PoseStage& stage) {
                                                                                 return stage.enabled;
                                                                             });
                                                      });
    if (baking || staged->document.defaultProfile == wem::ProfileId::Generic)
        return false;
    mdx.stageHooks = nullptr;
    const wem::ProfileId chosen = service_.Loader().SettleWemProfile(*staged, drawn);
    io::IContentProvider* provider = service_.Scene().ActiveContentProvider();
    OffFrameHost::Build job;
    job.session = session->Serial();
    job.generation = session->Generation();
    job.request = session->RebuildSerial();
    job.forced = forced;
    job.staged = staged;
    job.stagedMs = std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(
                       std::chrono::steady_clock::now() - started)
                       .count();
    job.built = std::async(std::launch::async, [staged, chosen, provider, mdx] {
        return io::BuildWemSource(*staged, chosen, {}, provider, nullptr, mdx, /*oneSet=*/false);
    });
    impl_->offFrame->build = std::move(job);
    return true;
}

bool EditService::LandOffFrame(Document& doc) {
    if (!impl_->offFrame->build)
        return false;
    if (impl_->offFrame->build->built.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return true;
    OffFrameHost::Build job = std::move(*impl_->offFrame->build);
    impl_->offFrame->build.reset();
    const io::WemSourceResult built = job.built.get();
    DocumentState& state = doc.state;
    edit::EditSession* session = state.edit.get();
    // Built from what the document no longer is, or under a rebuild made at
    // once since: dropped, and the next frame asks again.
    if (job.voided || !session || session->Serial() != job.session || session->Generation() != job.generation ||
        !built.ok()) {
        impl_->offFrame->dropped += job.voided ? 0u : 1u;
        return false;
    }
    impl_->offFrame->dropped = 0;
    service_.SetActiveScene(doc.scene);
    // What survives a rebuild (§10), off the actor it replaces.
    const model::Actor* previous = playback_.FocusActor();
    const u32 team = previous ? previous->teamColor : 0x000000FFu;
    const i32 sequence = previous ? previous->animation.ActiveSequenceIndex() : 0;
    const bool catchingUp = session->Stale() && !job.forced;
    const auto started = std::chrono::steady_clock::now();
    service_.Loader().RequestClearAll();
    model::Actor* hero = service_.Loader().SpawnWemSource(*job.staged, built, Matrix44f::identity());
    const f32 spawnMs = std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(
                            std::chrono::steady_clock::now() - started)
                            .count();
    if (LandActor(doc, hero, job.staged->document, team, sequence, catchingUp, job.request, job.stagedMs + spawnMs))
        std::printf("[viewer] Edit Mode: rebuilt off the frame, %.1f ms of it on the frame\n",
                    static_cast<double>(state.lastRebuildMs));
    return true;
}

} // namespace whiteout::flakes

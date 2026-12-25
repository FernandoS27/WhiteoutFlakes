#include "renderer/animation/animation_driver.h"

#include <algorithm>

namespace whiteout::flakes::renderer::animation {

using namespace ::whiteout::flakes::renderer::model;

void AnimationDriver::Bind(std::shared_ptr<model::IAnimationSource> source) {
    source_ = std::move(source);
    sequences_ = source_ ? source_->GetSequences() : std::vector<SequenceInfo>{};
    playlist_.SetTransitionPolicy(source_ ? source_->DefaultTransition() : TransitionPolicy{});
    // The model's own global loops, restated on every Bind because Bind is
    // both of the moments StarCraft II restates them: building the animation
    // state, and finishing an `.m3a` merge. A host that silenced one has to
    // silence it again afterwards, for the same reason its sequence *indices*
    // are stale — the table it named them in has been rebuilt.
    std::vector<i32> globals;
    for (i32 i = 0; i < (i32)sequences_.size(); ++i)
        if (sequences_[i].alwaysPlays)
            globals.push_back(i);
    playlist_.SetGlobalSequences(std::move(globals));
    // Rebuilt, not appended: Bind is how an actor changes model, and carrying a
    // previous model's solvers forward would aim bone indices at a different
    // skeleton.
    stages_.clear();
    if (source_)
        source_->CreatePoseStages(stages_);
}

void AnimationDriver::TakeOver(const AnimationDriver& from, i32 nowMs) {
    birthTimeMs_ = from.birthTimeMs_;
    const auto same = [](const SequenceInfo& a, const SequenceInfo& b) {
        return a.name == b.name && a.startMs == b.startMs && a.endMs == b.endMs;
    };
    if (std::equal(sequences_.begin(), sequences_.end(), from.sequences_.begin(), from.sequences_.end(), same)) {
        const TransitionPolicy policy = playlist_.Policy();
        playlist_ = from.playlist_;
        playlist_.SetTransitionPolicy(policy);
        timeMs_ = from.timeMs_;
        return;
    }
    if (sequences_.empty())
        return;
    const i32 count = static_cast<i32>(from.sequences_.size());
    const i32 raw = from.ActiveSequenceIndex();
    const SequenceInfo* was = count > 0 ? &from.sequences_[static_cast<usize>(((raw % count) + count) % count)] : nullptr;
    const auto it = was ? std::find_if(sequences_.begin(), sequences_.end(),
                                       [&](const SequenceInfo& s) { return s.name == was->name; })
                        : sequences_.end();
    const i32 rest = source_ ? source_->RestSequence() : -1;
    playlist_.CutToSequence(it != sequences_.end() ? static_cast<i32>(it - sequences_.begin()) : (std::max)(rest, 0));
    playlist_.Advance(nowMs, sequences_, false);
    if (it != sequences_.end())
        playlist_.SetPrimaryTimeMs(std::clamp(it->startMs + from.timeMs_ - was->startMs, it->startMs, it->endMs),
                                   nowMs, sequences_);
    timeMs_ = playlist_.PrimaryTimeMs();
}

void AnimationDriver::RefreshSequences() {
    if (!source_)
        return;
    sequences_ = source_->GetSequences();
    playlist_.SetTransitionPolicy(source_->DefaultTransition());
}

void AnimationDriver::Play(std::string_view sequenceName) {
    for (i32 i = 0; i < (i32)sequences_.size(); ++i) {
        if (sequences_[i].name == sequenceName) {
            Play(i);
            return;
        }
    }
}

void AnimationDriver::Advance(i32 nowMs, bool forceLoop) {
    if (!source_ || sequences_.empty())
        return;
    playlist_.Advance(nowMs, sequences_, forceLoop);
    timeMs_ = playlist_.PrimaryTimeMs();
}

std::vector<SequenceInfo> AnimationDriver::Sequences() const {
    return sequences_;
}

FrameState AnimationDriver::Evaluate(const Matrix44f& worldTransform, const Vector3f& cameraPos,
                                     i32 globalTimeMs, const Matrix44f& view) const {
    if (!source_)
        return {};
    // `clip` has to outlive the request — PoseRequest::clips is a view, and
    // OneClip deletes its rvalue overload so a temporary here would not
    // compile rather than dangle.
    const ClipRef clip{.sequence = ActiveSequenceIndex(), .timeMs = timeMs_};
    PoseRequest req = PoseRequest::OneClip(clip);
    req.globalTimeMs = globalTimeMs;
    req.world = worldTransform;
    req.cameraPos = cameraPos;
    req.view = view;
    return source_->Evaluate(req);
}

} // namespace whiteout::flakes::renderer::animation

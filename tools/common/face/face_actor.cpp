#include "face/face_actor.h"

#include "whiteout/flakes/sound_emitter.h"

#include <frostface/wfd/document.h>
#include <frostface/wfd/player.h>

#include <algorithm>
#include <cctype>

namespace whiteout::flakes::face {

namespace wfd = frostface::wfd;

bool SameSequenceName(std::string_view sequence, std::string_view name) {
    sequence = sequence.substr(0, sequence.find('\0'));
    return sequence.size() == name.size() &&
           std::equal(sequence.begin(), sequence.end(), name.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

// ---- ActorViewTarget -------------------------------------------------------

i32 ActorViewTarget::FindNode(std::string_view name) const {
    return view_.FindNode(name);
}

i32 ActorViewTarget::FindSequence(std::string_view name) const {
    const std::vector<SequenceInfo> sequences = view_.Sequences();
    for (usize i = 0; i < sequences.size(); ++i)
        if (SameSequenceName(sequences[i].name, name))
            return static_cast<i32>(i);
    return -1;
}

u32 ActorViewTarget::Play(i32 sequence, f32 weight) {
    return view_.Play(sequence, weight, 1.0f, /*loop=*/true, /*blendInMs=*/0, /*blendOutMs=*/-1);
}

void ActorViewTarget::Retune(u32 play, f32 weight) {
    view_.RetunePlay(play, weight, 1.0f, true);
}

void ActorViewTarget::Stop(u32 play, bool fade) {
    view_.StopPlay(play, fade ? -1 : 0);
}

void ActorViewTarget::SetPose(const FacePose& pose) {
    view_.SetFacePose(pose);
}

void ActorViewTarget::ClearPose() {
    view_.ClearFacePose();
}

// ---- FaceActor -------------------------------------------------------------

FaceActor::FaceActor() = default;
FaceActor::~FaceActor() = default;

bool FaceActor::Bind(std::shared_ptr<const FaceRigFile> rig, const IFaceTarget& target) {
    rig_ = std::move(rig);
    player_.reset();
    authoredPlayer_.reset();
    active_ = nullptr;
    playing_ = false;
    missing_.clear();
    if (!rig_ || !rig_->rig)
        return false;
    const wfd::Rig& r = rig_->rig->rig();
    nodeOf_.assign(r.bones.size(), -1);
    for (usize i = 0; i < r.bones.size(); ++i) {
        nodeOf_[i] = target.FindNode(r.bones[i].name);
        if (nodeOf_[i] < 0)
            missing_.push_back(r.bones[i].name);
    }
    if (!missing_.empty() && r.playback.binding == wfd::Binding::AllBones) {
        rig_.reset();
        return false;
    }
    // A layer plays the model animation it names, or its control's name.
    sequenceOf_.assign(r.layers.size(), -1);
    for (usize i = 0; i < r.layers.size(); ++i) {
        const wfd::Layer& layer = r.layers[i];
        const std::string& name = !layer.animation.empty() || layer.control >= r.controls.size()
                                      ? layer.animation
                                      : r.controls[layer.control].name;
        sequenceOf_[i] = target.FindSequence(name);
    }
    plays_.assign(r.layers.size(), 0);
    bones_.assign(r.bones.size(), wfd::BoneFrame{});
    layers_.assign(r.layers.size(), wfd::LayerFrame{});

    pose_.space = r.playback.space == wfd::Space::Matrix ? FacePose::Space::Matrix : FacePose::Space::Trs;
    pose_.descendants = r.playback.descendants == wfd::Descendants::Stay ? FacePose::Descendants::Stay
                                                                         : FacePose::Descendants::Follow;
    pose_.bones.clear();
    pose_.bones.reserve(r.bones.size());

    player_ = std::make_unique<wfd::FacePlayer>(*rig_->rig);
    if (rig_->authored)
        authoredPlayer_ = std::make_unique<wfd::FacePlayer>(*rig_->authored);
    return true;
}

bool FaceActor::Play(const FaceLine& line, std::shared_ptr<const wfd::Document> set,
                     std::unique_ptr<renderer::IVoice> voice, bool authoredSync, IFaceTarget& target) {
    if (!player_)
        return false;
    // A line asked for while one plays replaces it (decision 9).
    if (voice_)
        voice_->Stop();
    voice_.reset();
    wfd::FacePlayer* next = authoredSync && authoredPlayer_ ? authoredPlayer_.get() : player_.get();
    if (active_ && active_ != next)
        active_->clear();

    set_ = std::move(set);
    const wfd::Document* documents[2];
    usize count = 0;
    if (set_)
        documents[count++] = set_.get();
    documents[count++] = rig_->document.get();
    wfd::Library library;
    library.documents = std::span<const wfd::Document* const>(documents, count);
    library.defaultFallback = rig_->game == FaceGame::StarCraft2;
    if (!next->start(line.group, line.line, library)) {
        active_ = nullptr;
        playing_ = false;
        DriveLayers(target, /*ended=*/true);
        target.ClearPose();
        return false;
    }
    active_ = next;
    line_ = line;
    voice_ = std::move(voice);
    if (voice_)
        active_->setVoiceLength(static_cast<f32>(voice_->Length()));
    time_ = active_->lineStart();
    playing_ = true;
    voiceStarted_ = false;
    followVoice_ = true;
    voicePaused_ = false;
    ApplyMute();
    return true;
}

void FaceActor::Stop() {
    if (!playing_ || !active_)
        return;
    active_->stop(time_);
    if (voice_)
        voice_->Stop();
}

f32 FaceActor::Start() const {
    return active_ ? active_->lineStart() : 0.0f;
}

f32 FaceActor::End() const {
    return active_ ? active_->end() : 0.0f;
}

void FaceActor::Tick(f32 dt, bool paused, f32 speed, IFaceTarget& target) {
    if (!playing_ || !active_)
        return;
    if (voice_) {
        if (paused != voicePaused_) {
            paused ? voice_->Pause() : voice_->Resume();
            voicePaused_ = paused;
        }
        // Off its own speed the voice is no clock: muted, and let go for the
        // rest of the line.
        if (speed != 1.0f && followVoice_) {
            followVoice_ = false;
            ApplyMute();
        }
    }
    if (!paused) {
        const f32 voiceStart = active_->voiceStart();
        if (voice_ && !voiceStarted_) {
            time_ += dt * speed;
            if (time_ >= voiceStart) {
                time_ = voiceStart;
                voice_->Start();
                voiceStarted_ = true;
            }
        } else if (voice_ && followVoice_ && !voice_->Ended()) {
            // Held at the voice's start until the device plays it.
            time_ = voiceStart + static_cast<f32>(voice_->Position());
        } else {
            time_ += dt * speed;
        }
    }

    const wfd::FaceFrame frame{{}, bones_, layers_};
    const wfd::TickStatus status = active_->tick(time_, frame);
    if (status == wfd::TickStatus::Playing) {
        WritePose(target);
        DriveLayers(target, /*ended=*/false);
        return;
    }
    // Ended, or nothing to play: the bones are the body's again.
    playing_ = false;
    DriveLayers(target, /*ended=*/true);
    target.ClearPose();
    if (voice_)
        voice_->Stop();
    voice_.reset();
}

void FaceActor::SetMuted(bool muted) {
    muted_ = muted;
    ApplyMute();
}

void FaceActor::ApplyMute() {
    if (voice_)
        voice_->SetMuted(muted_ || !followVoice_);
}

void FaceActor::Clear(IFaceTarget& target) {
    if (active_)
        active_->clear();
    playing_ = false;
    DriveLayers(target, /*ended=*/true);
    target.ClearPose();
    if (voice_)
        voice_->Stop();
    voice_.reset();
}

void FaceActor::Release() {
    if (active_)
        active_->clear();
    playing_ = false;
    std::fill(plays_.begin(), plays_.end(), 0u);
    if (voice_)
        voice_->Stop();
    voice_.reset();
}

void FaceActor::WritePose(IFaceTarget& target) {
    pose_.bones.clear();
    for (usize i = 0; i < bones_.size(); ++i) {
        if (nodeOf_[i] < 0 || !(bones_[i].blend > 0.0f))
            continue;
        const wfd::Transform& l = bones_[i].local;
        FaceBone bone;
        bone.node = nodeOf_[i];
        bone.position = {l.position.x, l.position.y, l.position.z};
        bone.rotation = Quaternion{l.rotation.x, l.rotation.y, l.rotation.z, l.rotation.w};
        bone.scale = {l.scale.x, l.scale.y, l.scale.z};
        bone.blend = bones_[i].blend;
        pose_.bones.push_back(bone);
    }
    target.SetPose(pose_);
}

void FaceActor::DriveLayers(IFaceTarget& target, bool ended) {
    for (usize i = 0; i < plays_.size(); ++i) {
        const bool on = !ended && i < layers_.size() && layers_[i].on && sequenceOf_[i] >= 0;
        if (on) {
            if (plays_[i] == 0)
                plays_[i] = target.Play(sequenceOf_[i], layers_[i].weight);
            else
                target.Retune(plays_[i], layers_[i].weight);
        } else if (plays_[i] != 0) {
            // At once while the line plays; with its own blend out when it ends.
            target.Stop(plays_[i], ended);
            plays_[i] = 0;
        }
    }
}

} // namespace whiteout::flakes::face

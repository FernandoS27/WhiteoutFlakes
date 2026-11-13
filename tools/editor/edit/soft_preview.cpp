#include "edit/soft_preview.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace whiteout::flakes::edit {

namespace {

/// A body as a run over a clip reads it: with its Jiggles' sliders taken out,
/// which is what the pass with no memory reads, and those sliders apart. A
/// held slider moves the body under the same key.
struct BodyRead {
    std::vector<u8> rest;
    std::vector<u8> sliders;
    const wem::SoftJiggle* acting = nullptr; ///< The Jiggle that acts, in the body read.
};

BodyRead ReadBody(const wem::SoftBody& body) {
    BodyRead read;
    wem::SoftBody rest = body;
    for (wem::SoftEffect& effect : rest.effects) {
        if (!effect.jiggle)
            continue;
        const std::vector<u8> bytes = wem::ReflectBytes(*effect.jiggle);
        read.sliders.insert(read.sliders.end(), bytes.begin(), bytes.end());
        effect.jiggle = wem::SoftJiggle{};
    }
    for (const wem::SoftEffect& effect : body.effects)
        if (read.acting == nullptr && effect.enabled && effect.kind == wem::SoftEffectKind::Jiggle && effect.jiggle)
            read.acting = &*effect.jiggle;
    read.rest = wem::ReflectBytes(rest);
    return read;
}

template <class T>
u64 Bytes(const std::vector<T>& list) {
    return static_cast<u64>(list.size()) * sizeof(T);
}

/// What @p goal holds, in bytes: all but a little of it is a step's.
u64 HeldBytes(const wem::SoftGoalRun& goal) {
    u64 held = Bytes(goal.drive.driven) + Bytes(goal.drive.carriers) + Bytes(goal.drive.level) +
               Bytes(goal.drive.pushed) + Bytes(goal.drive.colliders) + Bytes(goal.skins) + Bytes(goal.volume) +
               Bytes(goal.ridden) + Bytes(goal.run.departures) + Bytes(goal.run.acts);
    for (const wem::SoftGoalRun::Random& random : goal.random)
        held += Bytes(random.amount);
    return held;
}

} // namespace

/// One job at a time, on a thread of its own. What is under "the job's" is the
/// thread's while it runs and the host's once `done` is set: no lock.
struct SoftPreview::Aside {
    std::thread thread;
    std::atomic<bool> done{false};
    std::atomic<bool> cancel{false};
    bool running = false;

    // The job's.
    wem::Document document; ///< A copy, let go as the job ends.
    u32 model = 0;
    u32 clip = 0;
    u64 key = 0;
    u64 keep = 0;
    std::vector<u32> ids;
    std::vector<std::vector<u8>> rest; ///< Per body, what the host read of it as the job began.
    /// By body as `ids`, kept from job to job with their goals: a slider of a
    /// Jiggle runs the swing alone here too.
    std::vector<Swung> entries;
    wem::SoftModesCache modes;
    f32 ms = 0.0f;
    bool ran = false;

    ~Aside() {
        cancel = true;
        if (thread.joinable())
            thread.join();
    }

    void Run() {
        const auto began = std::chrono::steady_clock::now();
        f32 dt = 0.0f;
        const u32 steps = wem::BakeStepsOf(document, clip, dt);
        // The pose to the second with the constraints on, as the bake's pass
        // reads it (soft design §11.1).
        const wem::Animator animator(document, model);
        const wem::SoftPoseAt poseAt = [&](f32 at, std::vector<Matrix44f>& out) {
            wem::Pose from;
            wem::SoftSourcePose(document, animator, clip, at, from);
            out = std::move(from.skinning);
        };
        ran = false;
        for (usize b = 0; b < ids.size() && !cancel.load(); ++b)
            ran = RunBody(document, model, ids[b], clip, steps, dt, key, poseAt, false, keep, entries[b], modes,
                          &cancel) ||
                  ran;
        ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - began).count();
        document = wem::Document{};
        done = true;
    }
};

SoftPreview::SoftPreview() = default;
SoftPreview::~SoftPreview() = default;

void SoftPreview::Reset() {
    key_ = ~0ull;
    stepped_ = false;
    moved_ = false;
    ids_.clear();
    lumps_.clear();
    steppers_.clear();
    results_.clear();
    departures_.clear();
    swung_.clear();
    mixed_.clear();
    swingStamp_ = ~0ull;
    swingClip_ = ~0u;
    swings_ = false;
}

void SoftPreview::Ensure(const wem::Document& document, u32 model, u64 key) {
    if (key == key_)
        return;
    Reset();
    key_ = key;
    if (model >= document.models.size())
        return;
    for (const wem::SoftBody& body : document.models[model].physics.soft) {
        ids_.push_back(body.id);
        lumps_.push_back(static_cast<u32>(body.lumps.size()));
        steppers_.push_back(std::make_unique<wem::SoftStepper>(document, model, body.id));
    }
    results_.resize(steppers_.size());
}

void SoftPreview::Step(std::span<const Matrix44f> skin, const wem::SoftClock& clock, const wem::SoftPoseAt& poseAt,
                       u64 stamp) {
    if (stepped_ && stamp == stamp_ && clock.clip == clock_.clip && clock.seconds == clock_.seconds)
        return;
    stamp_ = stamp;
    clock_ = clock;
    stepped_ = true;
    moved_ = false;
    departures_.clear();
    for (usize b = 0; b < steppers_.size(); ++b) {
        steppers_[b]->step(skin, clock, poseAt, results_[b]);
        moved_ = moved_ || results_[b].moved;
        // A body with no point steps to nothing: its lumps are still counted.
        const usize start = departures_.size();
        departures_.insert(departures_.end(), results_[b].departures.begin(), results_[b].departures.end());
        departures_.resize(start + lumps_[b]);
    }
}

bool SoftPreview::RunBody(const wem::Document& document, u32 model, u32 id, u32 clip, u32 steps, f32 dt, u64 key,
                          const wem::SoftPoseAt& poseAt, bool held, u64 keep, Swung& entry,
                          wem::SoftModesCache& modes, const std::atomic<bool>* cancel) {
    const wem::SoftBody* body = document.models[model].physics.softBody(id);
    // A Jiggle, or a Wobble on *Random*: what is found over the whole clip.
    if (body == nullptr || steps == 0 || !wem::SoftRunsWhole(*body)) {
        entry = Swung{};
        return false;
    }
    BodyRead read = ReadBody(*body);
    const bool stale = entry.key != key || entry.clip != clip || entry.rest != read.rest;
    const bool mixed = read.acting != nullptr && (read.acting->holdShape != entry.holdShape ||
                                                  read.acting->keepVolume != entry.keepVolume ||
                                                  read.acting->keepInPlace != entry.keepInPlace);
    // Shown as it stood; the stamp moves again when the slider is let go.
    if (held && !stale && mixed && entry.run.swings)
        return false;
    if (!stale && entry.jiggle == read.sliders)
        return false;
    if (stale || !entry.kept) {
        entry.goal = wem::RunSoftGoal(document, model, id, clip, steps, dt, poseAt, cancel);
        if (cancel != nullptr && cancel->load()) {
            entry = Swung{};
            return false;
        }
        entry.key = key;
        entry.clip = clip;
        entry.rest = std::move(read.rest);
    }
    entry.run = wem::SwingSoft(document, model, id, entry.goal, &modes);
    entry.jiggle = std::move(read.sliders);
    if (read.acting != nullptr) {
        entry.holdShape = read.acting->holdShape;
        entry.keepVolume = read.acting->keepVolume;
        entry.keepInPlace = read.acting->keepInPlace;
    }
    entry.kept = HeldBytes(entry.goal) <= keep;
    if (!entry.kept)
        entry.goal = wem::SoftGoalRun{};
    return true;
}

void SoftPreview::Swing(const wem::Document& document, u32 model, u32 clip, const wem::SoftPoseAt& poseAt,
                        u64 stamp, bool held) {
    if (stamp == swingStamp_ && clip == swingClip_)
        return;
    swingStamp_ = stamp;
    swingClip_ = clip;
    swings_ = false;
    swung_.resize(ids_.size());
    if (model >= document.models.size() || !poseAt)
        return;
    f32 dt = 0.0f;
    const u32 steps = wem::BakeStepsOf(document, clip, dt);
    const auto began = std::chrono::steady_clock::now();
    bool ran = false;
    for (usize b = 0; b < ids_.size(); ++b) {
        ran = RunBody(document, model, ids_[b], clip, steps, dt, key_, poseAt, held, keep_, swung_[b], modes_,
                      nullptr) ||
              ran;
        swings_ = swings_ || swung_[b].run.swings;
    }
    if (ran)
        swingMs_ = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - began).count();
}

void SoftPreview::SwingAside(const wem::Document& document, u32 model, u32 clip, u64 stamp, bool held) {
    if (!aside_)
        aside_ = std::make_unique<Aside>();
    Aside& aside = *aside_;
    bool landed = false;
    if (aside.running && aside.done.load()) {
        if (aside.thread.joinable())
            aside.thread.join();
        aside.running = false;
        landed = true;
        // A job the document has left is no run of it. What it found is taken
        // without what throws the swing: that stays with the worker.
        if (!aside.cancel.load() && aside.key == key_ && aside.ids == ids_) {
            swung_.resize(ids_.size());
            for (usize b = 0; b < ids_.size(); ++b) {
                const Swung& made = aside.entries[b];
                Swung& shown = swung_[b];
                shown.key = made.key;
                shown.clip = made.clip;
                shown.rest = made.rest;
                shown.jiggle = made.jiggle;
                shown.holdShape = made.holdShape;
                shown.keepVolume = made.keepVolume;
                shown.keepInPlace = made.keepInPlace;
                shown.run = made.run;
            }
            if (aside.ran)
                swingMs_ = aside.ms;
        }
    }
    const bool stands = asideNow_ || asideKey_ == key_;
    asideKey_ = key_;
    if (!landed && stamp == swingStamp_ && clip == swingClip_)
        return;
    swingStamp_ = stamp;
    swingClip_ = clip;
    swings_ = false;
    swung_.resize(ids_.size());
    if (model >= document.models.size())
        return;
    f32 dt = 0.0f;
    const u32 steps = wem::BakeStepsOf(document, clip, dt);
    bool wanted = false;
    std::vector<std::vector<u8>> rest(ids_.size());
    for (usize b = 0; b < ids_.size(); ++b) {
        Swung& entry = swung_[b];
        const wem::SoftBody* body = document.models[model].physics.softBody(ids_[b]);
        if (body == nullptr || steps == 0 || !wem::SoftRunsWhole(*body)) {
            entry = Swung{};
            continue;
        }
        BodyRead read = ReadBody(*body);
        // A run of the document as it stands but for the Jiggle's sliders is
        // shown until the next lands: the swing follows a slider a job late.
        // Any other is not the body's any more, and is shown without.
        const bool shown = entry.key == key_ && entry.clip == clip && entry.rest == read.rest;
        if (!shown)
            entry = Swung{};
        const bool mixed = read.acting != nullptr && (read.acting->holdShape != entry.holdShape ||
                                                      read.acting->keepVolume != entry.keepVolume ||
                                                      read.acting->keepInPlace != entry.keepInPlace);
        const bool asItIs = held && shown && mixed && entry.run.swings;
        wanted = wanted || !(asItIs || (shown && entry.jiggle == read.sliders));
        swings_ = swings_ || entry.run.swings;
        rest[b] = std::move(read.rest);
    }
    if (aside.running) {
        // It lands either way, and this is asked again then.
        if (aside.key != key_ || aside.clip != clip || aside.ids != ids_ || aside.rest != rest)
            aside.cancel = true;
        return;
    }
    if (!wanted)
        return;
    if (!stands) {
        // Asked again on the next call, when the edit has stood a frame.
        swingStamp_ = ~0ull;
        return;
    }
    // What the worker kept for a body is that body's, whatever the order now.
    std::vector<Swung> entries(ids_.size());
    for (usize b = 0; b < ids_.size(); ++b)
        for (usize e = 0; e < aside.ids.size() && e < aside.entries.size(); ++e)
            if (aside.ids[e] == ids_[b])
                entries[b] = std::move(aside.entries[e]);
    aside.entries = std::move(entries);
    aside.document = document;
    aside.model = model;
    aside.clip = clip;
    aside.key = key_;
    aside.keep = keep_;
    aside.ids = ids_;
    aside.rest = std::move(rest);
    aside.done = false;
    aside.cancel = false;
    aside.running = true;
    aside.thread = std::thread([&aside] { aside.Run(); });
}

bool SoftPreview::Solving() const {
    return aside_ && aside_->running;
}

void SoftPreview::WaitSwing(const wem::Document& document, u32 model, u32 clip, u64 stamp, bool held) {
    // A job lands and the next may start: twice is a stopped one and its own.
    asideNow_ = true;
    for (int turn = 0; turn < 4; ++turn) {
        SwingAside(document, model, clip, stamp, held);
        if (!Solving())
            break;
        if (aside_->thread.joinable())
            aside_->thread.join();
    }
    if (Solving())
        SwingAside(document, model, clip, stamp, held);
    asideNow_ = false;
}

u64 SoftPreview::Kept() const {
    u64 kept = 0;
    for (const Swung& entry : swung_)
        kept += HeldBytes(entry.goal);
    return kept;
}

std::span<const wem::Transform> SoftPreview::At(f32 seconds) {
    if (!swings_)
        return departures_;
    mixed_ = departures_;
    usize start = 0;
    for (usize b = 0; b < ids_.size() && b < swung_.size(); start += lumps_[b], ++b) {
        const wem::SoftRun& run = swung_[b].run;
        if (!run.swings || run.lumps != lumps_[b] || run.steps == 0 || !(run.dt > 0.0f) ||
            start + run.lumps > mixed_.size())
            continue;
        const f32 at = std::clamp(seconds / run.dt, 0.0f, static_cast<f32>(run.steps));
        const u32 low = std::min(static_cast<u32>(at), run.steps);
        const u32 high = std::min(low + 1, run.steps);
        const f32 u = at - static_cast<f32>(low);
        const wem::Transform* a = run.at(low);
        const wem::Transform* c = run.at(high);
        for (u32 k = 0; k < run.lumps; ++k) {
            wem::Transform& out = mixed_[start + k];
            out.translation = a[k].translation + (c[k].translation - a[k].translation) * u;
            out.scale = a[k].scale + (c[k].scale - a[k].scale) * u;
            // The shorter way round, and straight between: a step is a small turn.
            const f32 side = a[k].rotation.dot(c[k].rotation) < 0.0f ? -1.0f : 1.0f;
            out.rotation = Quaternion{a[k].rotation.x + (c[k].rotation.x * side - a[k].rotation.x) * u,
                                      a[k].rotation.y + (c[k].rotation.y * side - a[k].rotation.y) * u,
                                      a[k].rotation.z + (c[k].rotation.z * side - a[k].rotation.z) * u,
                                      a[k].rotation.w + (c[k].rotation.w * side - a[k].rotation.w) * u}
                               .normalized();
        }
    }
    return mixed_;
}

const wem::SoftRun* SoftPreview::RunOf(u32 body) const {
    for (usize b = 0; b < ids_.size() && b < swung_.size(); ++b)
        if (ids_[b] == body && swung_[b].run.swings)
            return &swung_[b].run;
    return nullptr;
}

const wem::SoftStepResult* SoftPreview::ResultOf(u32 body) const {
    for (usize b = 0; b < ids_.size(); ++b)
        if (ids_[b] == body && stepped_)
            return &results_[b];
    return nullptr;
}

const wem::SoftStepper* SoftPreview::StepperOf(u32 body) const {
    for (usize b = 0; b < ids_.size(); ++b)
        if (ids_[b] == body)
            return steppers_[b].get();
    return nullptr;
}

u32 SoftPreview::FollowsSamples(f32 duration) {
    return std::max<u32>(1, static_cast<u32>(std::ceil(std::max(duration, 0.0f) * 15.0f))) + 1;
}

f32 SoftPreview::FollowsTime(u32 sample, f32 duration) {
    return std::min(static_cast<f32>(sample) / 15.0f, std::max(duration, 0.0f));
}

wem::SoftFitReport SoftPreview::FitAt(const wem::Document& document, u32 body, u32 clip, f32 seconds,
                                      const wem::SoftPoseAt& poseAt, bool* moved) const {
    if (moved)
        *moved = false;
    const wem::SoftStepper* stepper = StepperOf(body);
    if (stepper == nullptr || stepper->empty() || clip >= document.clips.size() || !poseAt)
        return {};
    std::vector<Matrix44f> skin;
    wem::SoftStepResult out;
    poseAt(seconds, skin);
    stepper->step(skin, wem::SoftClock{clip, seconds}, poseAt, out);
    if (moved)
        *moved = out.moved;
    return out.fit;
}

f32 SoftPreview::FollowsOver(const wem::Document& document, u32 body, u32 clip, const wem::SoftPoseAt& poseAt,
                             f32* worst) const {
    if (worst)
        *worst = 0.0f;
    if (clip >= document.clips.size())
        return 0.0f;
    const f32 duration = document.clips[clip].duration;
    f32 farthest = 0.0f, largest = 0.0f, missed = 0.0f;
    u32 asked = 0;
    for (u32 s = 0; s < FollowsSamples(duration); ++s) {
        const wem::SoftFitReport fit = FitAt(document, body, clip, FollowsTime(s, duration), poseAt);
        farthest = std::max(farthest, fit.worstMiss);
        largest = std::max(largest, fit.largestMove);
        if (fit.largestMove > 0.0f) {
            missed += fit.meanMiss;
            ++asked;
        }
    }
    if (!(largest > 1e-9f) || asked == 0)
        return 0.0f;
    if (worst)
        *worst = farthest / largest;
    return missed / static_cast<f32>(asked) / largest;
}

} // namespace whiteout::flakes::edit

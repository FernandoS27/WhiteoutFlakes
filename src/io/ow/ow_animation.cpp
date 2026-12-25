#include "io/ow/ow_animation.h"

#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_files.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/pose_request.h"

#include <whiteout/models/ow/entity.h>
#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <tuple>
#include <unordered_map>

namespace whiteout::flakes::io {

namespace ow = ::whiteout::models::ow;

namespace {

constexpr usize kClipsKept = 8;

f32 Dot(const Quaternion& a, const Quaternion& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

Quaternion Normalized(const Quaternion& q) {
    const f32 length = std::sqrt(Dot(q, q));
    return length > 1e-6f ? Quaternion{q.x / length, q.y / length, q.z / length, q.w / length}
                          : Quaternion{0, 0, 0, 1};
}

// Both applied to a vector, @p first first.
Quaternion Then(const Quaternion& first, const Quaternion& second) {
    const Quaternion &a = second, &b = first;
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Vector3f Mix(const Vector3f& a, const Vector3f& b, f32 w) {
    return {a.x + (b.x - a.x) * w, a.y + (b.y - a.y) * w, a.z + (b.z - a.z) * w};
}

Quaternion Mix(const Quaternion& a, const Quaternion& b, f32 w) {
    const f32 to = Dot(a, b) < 0.0f ? -w : w;
    const f32 from = 1.0f - w;
    return Normalized({a.x * from + b.x * to, a.y * from + b.y * to, a.z * from + b.z * to,
                       a.w * from + b.w * to});
}

} // namespace

std::shared_ptr<OwAnimation> OwAnimation::Load(std::span<const OwCatalog::Use> uses,
                                               const ow::Skeleton& skeleton, OwAssetCache& cache,
                                               const OwWorn& worn, Guid menuSet) {
    IContentProvider* provider = cache.Provider();
    if (!provider || uses.empty() || skeleton.bones.empty())
        return nullptr;
    const auto began = std::chrono::steady_clock::now();
    const auto unique = [](std::vector<Guid>& guids) {
        std::sort(guids.begin(), guids.end());
        guids.erase(std::unique(guids.begin(), guids.end()), guids.end());
        std::erase(guids, Guid{0});
    };
    std::vector<Guid> sets, clips;
    for (const OwCatalog::Use& use : uses) {
        sets.push_back(worn(use.blendTreeSet));
        clips.push_back(worn(use.animation));
    }
    unique(sets);
    unique(clips);
    struct Named {
        u32 sets = 0; // that have it
        bool menus = false;
    };
    std::unordered_map<Guid, Named> named; // by clip
    ow::Parser parser;
    OwReadFiles(*provider, sets, [&](usize i, std::vector<u8>&& bytes) {
        if (const auto set = parser.parseBlendTreeSet(bytes))
            for (const Guid reference : set->clips) {
                const Guid clip = worn(reference);
                clips.push_back(clip);
                Named& by = named[clip];
                ++by.sets;
                by.menus |= menuSet != 0 && sets[i] == worn(menuSet);
            }
    });
    unique(clips);
    std::vector<File> files(clips.size());
    std::vector<Guid> effects;
    std::unordered_map<Guid, std::vector<usize>> withEffect; // effect -> files
    OwReadFiles(*provider, clips, [&](usize i, std::vector<u8>&& bytes) {
        if (const auto info = parser.parseClipInfo(bytes); info && info->effect != 0) {
            const Guid effect = worn(info->effect);
            effects.push_back(effect);
            withEffect[effect].push_back(i);
        }
        const Named& by = named[clips[i]];
        files[i] = {clips[i], std::move(bytes), std::max(1u, by.sets), by.menus, {}};
    });
    unique(effects);
    OwReadFiles(*provider, effects, [&](usize i, std::vector<u8>&& bytes) {
        auto commands = parser.parseClipEffect(bytes);
        if (!commands)
            return;
        std::erase_if(*commands, [](const ow::ChildCommand& c) {
            return c.action != ow::ChildCommand::kPlay || c.clip == 0 || c.child == 0;
        });
        for (ow::ChildCommand& command : *commands)
            command.clip = worn(command.clip);
        for (const usize file : withEffect[effects[i]])
            files[file].commands = *commands;
    });

    auto animation = std::make_shared<OwAnimation>(std::move(files), skeleton);
    const auto took = std::chrono::steady_clock::now() - began;
    std::fprintf(stderr, "[ow] %zu clips of %zu in %zu sets, rest %d, %lld ms\n",
                 animation->sequences_.size(), clips.size(), sets.size(), animation->rest_,
                 static_cast<long long>(
                     std::chrono::duration_cast<std::chrono::milliseconds>(took).count()));
    return animation->sequences_.empty() ? nullptr : animation;
}

OwAnimation::OwAnimation(std::vector<File> files, const ow::Skeleton& skeleton, Idle idle) {
    for (usize b = 0; b < skeleton.bones.size(); ++b) {
        bind_.push_back(skeleton.bones[b].local);
        if (skeleton.bones[b].id)
            boneById_.try_emplace(*skeleton.bones[b].id, static_cast<i32>(b));
    }
    ow::Parser parser;
    for (File& file : files) {
        const auto info = parser.parseClipInfo(file.bytes);
        if (!info)
            continue;
        const Group group = info->additive   ? Group::Additive
                            : info->fullBody ? Group::FullBody
                                             : Group::Partial;
        sequences_.push_back({file.guid, group, *info, std::move(file.bytes), file.sets,
                              file.menus, std::move(file.commands)});
    }
    std::sort(sequences_.begin(), sequences_.end(), [](const Sequence& a, const Sequence& b) {
        return a.group != b.group ? a.group < b.group : a.guid < b.guid;
    });
    if (idle == Idle::Clip)
        rest_ = PickRest();
}

std::vector<ow::Guid> OwAnimation::ClipsFor(Guid child) const {
    std::vector<Guid> out;
    for (const Sequence& sequence : sequences_)
        for (const ow::ChildCommand& command : sequence.commands)
            if (child != 0 && command.child == child)
                out.push_back(command.clip);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

ClipRef OwAnimation::PlayOf(Guid child, const OwAnimation& its, const ClipRef& play) const {
    ClipRef out = play;
    out.sequence = kAtRest;
    if (play.sequence < 0 || static_cast<usize>(play.sequence) >= sequences_.size())
        return out;
    // The last to have started by now.
    const f32 now = static_cast<f32>(play.timeMs) / 1000.0f;
    f32 latest = -1.0f;
    for (const ow::ChildCommand& command :
         sequences_[static_cast<usize>(play.sequence)].commands) {
        if (command.child != child || command.start > now || command.start < latest)
            continue;
        const auto clip = std::find_if(its.sequences_.begin(), its.sequences_.end(),
                                       [&](const Sequence& s) { return s.guid == command.clip; });
        if (clip == its.sequences_.end())
            continue;
        latest = command.start;
        out.sequence = static_cast<i32>(clip - its.sequences_.begin());
        out.timeMs = static_cast<i32>((now - command.start) * 1000.0f);
    }
    return out;
}

std::vector<SequenceInfo> OwAnimation::SequenceTable() const {
    std::vector<SequenceInfo> out;
    out.reserve(sequences_.size());
    for (const Sequence& sequence : sequences_) {
        char name[64];
        std::snprintf(name, sizeof(name), "%llX (%.1f s)",
                      static_cast<unsigned long long>(ow::assetIndex(sequence.guid)),
                      sequence.info.duration);
        SequenceInfo info;
        if (sequence.group != Group::FullBody)
            info.name = (sequence.group == Group::Partial ? partialLabel_ : additiveLabel_) + ": ";
        info.name += name;
        info.startMs = 0;
        info.endMs = std::max(1, static_cast<i32>(std::lround(sequence.info.duration * 1000.0f)));
        out.push_back(std::move(info));
    }
    return out;
}

void OwAnimation::SetGroupLabels(std::string_view partial, std::string_view additive) {
    partialLabel_ = partial;
    additiveLabel_ = additive;
}

i32 OwAnimation::PickRest() const {
    constexpr f32 kShortestIdle = 0.5f;    // seconds
    constexpr f32 kLoopsWithin = 0.0003f;  // a mean of 1 - |cos| of the half angle: 3 degrees
    constexpr f32 kStillWithin = 0.00001f; // and half a degree
    u32 mostSets = 0;
    i32 best = -1;
    for (usize s = 0; s < sequences_.size(); ++s) {
        const Sequence& sequence = sequences_[s];
        if (sequence.group != Group::FullBody)
            continue;
        mostSets = std::max(mostSets, sequence.sets);
        if (sequence.menus && sequence.info.duration >= kShortestIdle &&
            (best < 0 || sequence.info.duration > sequences_[static_cast<usize>(best)].info.duration))
            best = static_cast<i32>(s);
    }
    if (best >= 0)
        return best;
    // An idle, then a clip that at least is not over at once; by how much it
    // moves and by how far it is from ending where it starts.
    std::tuple<bool, bool, f32> bestRank;
    for (usize s = 0; s < sequences_.size(); ++s) {
        if (sequences_[s].group != Group::FullBody || sequences_[s].sets != mostSets)
            continue;
        const Playing clip = Read(static_cast<i32>(s));
        f32 open = 0.0f, moves = 0.0f;
        usize turning = 0;
        for (const ow::Track& track : clip.clip.tracks) {
            const std::vector<Quaternion>& keys = track.rotation.values;
            if (keys.empty())
                continue;
            f32 furthest = 0.0f;
            for (const Quaternion& key : keys)
                furthest = std::max(furthest, 1.0f - std::fabs(Dot(keys.front(), key)));
            open += 1.0f - std::fabs(Dot(keys.front(), keys.back()));
            moves += furthest;
            ++turning;
        }
        const f32 count = static_cast<f32>(std::max<usize>(turning, 1));
        const bool lasts = sequences_[s].info.duration >= kShortestIdle;
        const bool idles = lasts && open / count < kLoopsWithin && moves / count > kStillWithin;
        const std::tuple rank{!idles, !lasts, idles ? moves / count : open / count};
        if (best < 0 || rank < bestRank) {
            best = static_cast<i32>(s);
            bestRank = rank;
        }
    }
    return best;
}

OwAnimation::Playing OwAnimation::Read(i32 sequence) const {
    Playing out;
    out.sequence = sequence;
    ow::Parser parser;
    if (auto clip = parser.parseClip(sequences_[static_cast<usize>(sequence)].bytes))
        out.clip = std::move(*clip);
    for (const ow::Track& track : out.clip.tracks) {
        const auto bone = boneById_.find(track.boneId);
        out.bones.push_back(bone == boneById_.end() ? -1 : bone->second);
    }
    return out;
}

const OwAnimation::Playing& OwAnimation::Clip(i32 sequence) const {
    const auto at =
        std::find_if(playing_.begin(), playing_.end(),
                     [&](const std::unique_ptr<Playing>& p) { return p->sequence == sequence; });
    if (at != playing_.end()) {
        std::rotate(at, at + 1, playing_.end());
    } else {
        if (playing_.size() >= kClipsKept)
            playing_.erase(playing_.begin());
        playing_.push_back(std::make_unique<Playing>(Read(sequence)));
    }
    return *playing_.back();
}

bool OwAnimation::SamplePlay(i32 sequence, i32 timeMs, std::vector<ow::BoneTransform>& pose) const {
    if (sequence == kAtRest)
        return true;
    if (sequence < 0 || static_cast<usize>(sequence) >= sequences_.size())
        return false;
    const Sequence& played = sequences_[static_cast<usize>(sequence)];
    if (played.group != Group::FullBody && rest_ >= 0) {
        const i32 length = std::max(
            1, static_cast<i32>(sequences_[static_cast<usize>(rest_)].info.duration * 1000.0f));
        SamplePlay(rest_, timeMs % length, pose);
    }
    const Playing& playing = Clip(sequence);
    const f32 frame = std::clamp(static_cast<f32>(timeMs) / 1000.0f * played.info.framesPerSecond,
                                 0.0f, static_cast<f32>(played.info.frameCount));
    for (usize t = 0; t < playing.clip.tracks.size(); ++t) {
        if (playing.bones[t] < 0)
            continue;
        ow::BoneTransform& bone = pose[static_cast<usize>(playing.bones[t])];
        const ow::TrackSample at = ow::sample(playing.clip.tracks[t], frame);
        if (played.group == Group::Additive) {
            // The turn is in the bone's own frame: a hinge turns about the same
            // axis here as in the full-body clips, to 0.99, only when read so.
            if (at.rotation)
                bone.rotation = Normalized(Then(*at.rotation, bone.rotation));
            if (at.translation)
                bone.translation = {bone.translation.x + at.translation->x,
                                    bone.translation.y + at.translation->y,
                                    bone.translation.z + at.translation->z};
            if (at.scale)
                bone.scale = {bone.scale.x * at.scale->x, bone.scale.y * at.scale->y,
                              bone.scale.z * at.scale->z};
            continue;
        }
        bone.rotation = at.rotation.value_or(bone.rotation);
        bone.translation = at.translation.value_or(bone.translation);
        bone.scale = at.scale.value_or(bone.scale);
    }
    return true;
}

bool OwAnimation::Pose(std::span<const ClipRef> plays, std::vector<ow::BoneTransform>& pose) const {
    pose = bind_;
    // Newest first; the first at full weight hides everything older. Fold from
    // it toward the newest, each over the pose so far by its weight.
    usize base = plays.size();
    for (usize k = 0; k < plays.size() && base == plays.size(); ++k)
        if (plays[k].weight >= 1.0f || k + 1 == plays.size())
            base = k;
    if (base == plays.size())
        return false;
    bool any = SamplePlay(plays[base].sequence, plays[base].timeMs, pose);
    std::vector<ow::BoneTransform> next;
    for (usize k = base; k-- > 0;) {
        next = bind_;
        if (!SamplePlay(plays[k].sequence, plays[k].timeMs, next))
            continue;
        if (!any) {
            pose.swap(next);
            any = true;
            continue;
        }
        const f32 weight = std::clamp(plays[k].weight, 0.0f, 1.0f);
        for (usize b = 0; b < pose.size(); ++b) {
            pose[b].rotation = Mix(pose[b].rotation, next[b].rotation, weight);
            pose[b].translation = Mix(pose[b].translation, next[b].translation, weight);
            pose[b].scale = Mix(pose[b].scale, next[b].scale, weight);
        }
    }
    return any;
}

} // namespace whiteout::flakes::io

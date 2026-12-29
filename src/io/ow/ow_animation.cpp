#include "io/ow/ow_animation.h"

#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_clip_roles.h"
#include "io/ow/ow_files.h"
#include "io/ow/ow_names.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/pose_request.h"

#include <whiteout/models/ow/blend_tree.h>
#include <whiteout/models/ow/entity.h>
#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace whiteout::flakes::io {

namespace ow = ::whiteout::models::ow;

namespace {

constexpr usize kClipsKept = 8;
constexpr u32 kRootBone = 1; ///< By its id, on every skeleton.

/// The file's name out of a listfile's path.
std::string NameIn(std::string_view path) {
    const usize folder = path.rfind('\\');
    path = path.substr(folder == std::string_view::npos ? 0 : folder + 1);
    return std::string(path.substr(0, path.rfind('.')));
}

/// Whose clip it is by its path: `ana` in `heroes\ana\animations\reload.stu`, `d_va_meka` in
/// `heroes\d_va\animations\d_va_meka\reload.stu`.
std::string WhoseIn(std::string_view path) {
    while (path.find('\\') != std::string_view::npos) {
        path = path.substr(0, path.rfind('\\'));
        const std::string_view folder = path.substr(path.rfind('\\') + 1);
        if (folder != "animations")
            return std::string(folder);
    }
    return {};
}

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

Quaternion Undone(const Quaternion& q) {
    return {-q.x, -q.y, -q.z, q.w};
}

/// Make the keys of a bone that rests as @p from ones for a bone that rests as @p to.
void Retarget(ow::Track& track, const ow::BoneTransform& from, const ow::BoneTransform& to,
              bool additive) {
    // How the bone lies at rest comes before the turn a clip gives it.
    const Quaternion between = Normalized(Then(to.rotation, Undone(from.rotation)));
    for (Quaternion& key : track.rotation.values)
        key = additive ? Then(Then(between, key), Undone(between)) : Then(between, key);
    if (additive)
        return;
    for (Vector3f& key : track.translation.values)
        key = {key.x + to.translation.x - from.translation.x,
               key.y + to.translation.y - from.translation.y,
               key.z + to.translation.z - from.translation.z};
    const auto ratio = [](f32 a, f32 b) { return std::fabs(b) > 1e-6f ? a / b : 1.0f; };
    for (Vector3f& key : track.scale.values)
        key = {key.x * ratio(to.scale.x, from.scale.x), key.y * ratio(to.scale.y, from.scale.y),
               key.z * ratio(to.scale.z, from.scale.z)};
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
                                               const OwWorn& worn, const HeroClips& hero) {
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
    sets.push_back(worn(hero.gallery));
    unique(sets);
    const std::vector<Guid> entitySets = sets;
    for (const Guid emote : hero.emotes)
        sets.push_back(worn(emote));
    unique(sets);
    const auto ofEntity = [&](Guid set) {
        return std::binary_search(entitySets.begin(), entitySets.end(), set);
    };
    struct Named {
        u32 sets = 0; // of the entities, that have it
        Guid source = 0; // what a skin has it stand for
        OwClipRole role;
        bool onceEverywhere = true;
        bool fullBody = false;
    };
    std::unordered_map<Guid, Named> named; // by clip
    for (const Guid clip : clips)
        named[clip].sets = 1;
    for (const std::vector<Guid>* unlocked : {&hero.intros, &hero.poses})
        for (const Guid reference : *unlocked) {
            clips.push_back(worn(reference));
            named[clips.back()].source = reference;
        }
    ow::Parser parser;
    struct SetRead {
        Guid guid;
        ow::BlendTreeSet set;
    };
    std::vector<SetRead> setsRead;
    std::vector<Guid> treeFiles;
    OwReadFiles(*provider, sets, [&](usize i, std::vector<u8>&& bytes) {
        auto set = parser.parseBlendTreeSet(bytes);
        if (!set)
            return;
        for (const Guid reference : set->clips) {
            const Guid clip = worn(reference);
            clips.push_back(clip);
            Named& by = named[clip];
            by.sets += ofEntity(sets[i]) ? 1 : 0;
            by.source = reference;
        }
        for (const ow::BlendTreeItem& item : set->items)
            treeFiles.push_back(item.tree);
        setsRead.push_back({sets[i], std::move(*set)});
    });
    unique(clips);
    std::vector<File> files(clips.size());
    std::vector<Guid> effects;
    std::unordered_map<Guid, std::vector<usize>> withEffect; // effect -> files
    const std::shared_ptr<const OwNames> names = cache.Names();
    OwReadFiles(*provider, clips, [&](usize i, std::vector<u8>&& bytes) {
        Named& by = named[clips[i]];
        if (const auto info = parser.parseClipInfo(bytes)) {
            by.fullBody = info->fullBody && !info->additive;
            if (info->effect != 0) {
                const Guid effect = worn(info->effect);
                effects.push_back(effect);
                withEffect[effect].push_back(i);
            }
        }
        std::string_view path = names ? names->PathOf(clips[i]) : std::string_view();
        if (names && path.empty())
            path = names->PathOf(by.source);
        files[i].guid = clips[i];
        files[i].bytes = std::move(bytes);
        files[i].sets = by.sets;
        files[i].name = NameIn(path);
        files[i].whose = WhoseIn(path);
    });
    unique(effects);
    OwReadFiles(*provider, effects, [&](usize i, std::vector<u8>&& bytes) {
        auto effect = parser.parseClipEffect(bytes);
        if (!effect)
            return;
        std::erase_if(effect->children, [](const ow::ChildCommand& c) {
            return c.action != ow::ChildCommand::kPlay || c.clip == 0 || c.child == 0;
        });
        for (ow::ChildCommand& command : effect->children)
            command.clip = worn(command.clip);
        for (const usize file : withEffect[effects[i]])
            files[file].effect = *effect;
    });

    unique(treeFiles);
    std::unordered_map<Guid, ow::BlendTree> trees;
    std::vector<Guid> wornTrees(treeFiles.size());
    std::ranges::transform(treeFiles, wornTrees.begin(), worn);
    OwReadFiles(*provider, wornTrees, [&](usize i, std::vector<u8>&& bytes) {
        if (auto tree = parser.parseBlendTree(bytes))
            trees[treeFiles[i]] = std::move(*tree);
    });
    // The set with the most clips is that of a match, and knows them best.
    std::ranges::stable_sort(setsRead, std::greater{},
                             [](const SetRead& read) { return read.set.clips.size(); });
    const Guid gallery = worn(hero.gallery);
    Guid idle = 0;
    for (const auto& [guid, set] : setsRead) {
        const OwClipRoles roles =
            OwRolesIn(set, trees, [&](Guid clip) { return named[clip].fullBody; }, worn);
        if (roles.idle != 0 && (guid == gallery || (idle == 0 && ofEntity(guid))))
            idle = roles.idle;
        for (const auto& [clip, role] : roles.clips) {
            Named& by = named[clip];
            by.onceEverywhere &= role.once;
            by.role.once = by.onceEverywhere;
            by.role.over = by.role.over != 0 ? by.role.over : role.over;
            by.role.skeleton = by.role.skeleton != 0 ? by.role.skeleton : role.skeleton;
        }
    }
    // A clip played without a tree is made for what its player says.
    std::vector<Guid> players;
    for (const OwCatalog::Use& use : uses)
        if (use.animation != 0)
            players.push_back(use.entity);
    unique(players);
    OwReadFiles(*provider, players, [&](usize, std::vector<u8>&& bytes) {
        if (const auto entity = parser.parseEntity(bytes); entity && entity->animation != 0)
            if (OwClipRole& role = named[worn(entity->animation)].role; role.skeleton == 0)
                role.skeleton = entity->clipSkeleton;
    });
    // An unlock's clip for what the gallery's are.
    const Guid heroSkeleton = named[idle].role.skeleton;
    for (const std::vector<Guid>* unlocked : {&hero.intros, &hero.poses})
        for (const Guid reference : *unlocked) {
            Named& by = named[worn(reference)];
            if (by.role.skeleton == 0)
                by.role.skeleton = heroSkeleton;
            by.role.once |= by.sets == 0 && unlocked == &hero.intros;
        }
    std::vector<Guid> skeletonFiles;
    for (const auto& [clip, by] : named)
        skeletonFiles.push_back(by.role.skeleton);
    unique(skeletonFiles);
    std::unordered_map<Guid, std::shared_ptr<const ow::Skeleton>> skeletons;
    OwReadFiles(*provider, skeletonFiles, [&](usize i, std::vector<u8>&& bytes) {
        if (auto from = parser.parseSkeleton(bytes))
            skeletons[skeletonFiles[i]] = std::make_shared<const ow::Skeleton>(std::move(*from));
    });
    for (File& file : files) {
        const OwClipRole& role = named[file.guid].role;
        file.idle = file.guid != 0 && file.guid == idle;
        file.once = role.once;
        file.over = role.over;
        file.madeFor = skeletons[role.skeleton];
    }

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
    std::unordered_map<Guid, Guid> layered; // on what
    for (File& file : files) {
        const auto info = parser.parseClipInfo(file.bytes);
        if (!info)
            continue;
        layered[file.guid] = file.over;
        const Group group = info->additive   ? Group::Additive
                            : info->fullBody ? Group::FullBody
                                             : Group::Partial;
        sequences_.push_back({file.guid, std::move(file.name), std::move(file.whose), group, *info,
                              std::move(file.bytes), file.sets, file.idle, file.once, -1,
                              std::move(file.madeFor), std::move(file.effect)});
    }
    std::sort(sequences_.begin(), sequences_.end(), [](const Sequence& a, const Sequence& b) {
        return std::tuple(a.group, a.name.empty(), std::string_view(a.name), a.guid) <
               std::tuple(b.group, b.name.empty(), std::string_view(b.name), b.guid);
    });
    std::unordered_map<Guid, i32> fullBody;
    for (usize s = 0; s < sequences_.size(); ++s)
        if (sequences_[s].group == Group::FullBody)
            fullBody.emplace(sequences_[s].guid, static_cast<i32>(s));
    for (Sequence& sequence : sequences_)
        if (const auto over = fullBody.find(layered[sequence.guid]);
            over != fullBody.end() && sequence.group != Group::FullBody)
            sequence.over = over->second;
    if (idle == Idle::Clip)
        rest_ = PickRest();
}

i32 OwAnimation::Under(i32 sequence) const {
    if (sequence < 0 || static_cast<usize>(sequence) >= sequences_.size())
        return -1;
    const Sequence& played = sequences_[static_cast<usize>(sequence)];
    if (played.group == Group::FullBody)
        return -1;
    return played.over >= 0 ? played.over : rest_;
}

std::vector<u32> OwAnimation::HeldBones(const ClipRef& play) const {
    std::vector<u32> out;
    if (play.sequence < 0 || static_cast<usize>(play.sequence) >= sequences_.size())
        return out;
    // The last to have started, until it is over; one without a length is until the clip is.
    const f32 now = static_cast<f32>(play.timeMs) / 1000.0f;
    const ow::RagdollCommand* latest = nullptr;
    for (const ow::RagdollCommand& command :
         sequences_[static_cast<usize>(play.sequence)].effect.ragdoll)
        if (command.start <= now && (!latest || command.start >= latest->start))
            latest = &command;
    // Nothing here lets go of the whole body.
    if (!latest || latest->mode == ow::RagdollMode::Whole ||
        (latest->duration > 0.0f && now >= latest->start + latest->duration))
        return out;
    for (const auto& [id, bone] : boneById_)
        if (!latest->simulates(id))
            out.push_back(static_cast<u32>(bone));
    return out;
}

std::vector<ow::Guid> OwAnimation::ClipsFor(Guid child) const {
    std::vector<Guid> out;
    for (const Sequence& sequence : sequences_)
        for (const ow::ChildCommand& command : sequence.effect.children)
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
    // The last to have started by now; a layer that says nothing leaves it to what it
    // plays over.
    f32 now = static_cast<f32>(play.timeMs) / 1000.0f;
    f32 latest = -1.0f;
    const auto says = [&](i32 sequence) {
        return std::ranges::any_of(sequences_[static_cast<usize>(sequence)].effect.children,
                                   [&](const ow::ChildCommand& c) { return c.child == child; });
    };
    const i32 under = Under(play.sequence);
    const i32 saying = under >= 0 && !says(play.sequence) ? under : play.sequence;
    if (saying != play.sequence)
        now = std::fmod(now, std::max(
                                 sequences_[static_cast<usize>(saying)].info.duration, 0.001f));
    for (const ow::ChildCommand& command :
         sequences_[static_cast<usize>(saying)].effect.children) {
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
    std::unordered_map<std::string_view, u32> called;
    std::map<std::pair<std::string_view, std::string_view>, u32> calledOf;
    for (const Sequence& sequence : sequences_) {
        ++called[sequence.name];
        ++calledOf[{sequence.name, sequence.whose}];
    }
    for (const Sequence& sequence : sequences_) {
        const auto id = static_cast<unsigned long long>(ow::assetIndex(sequence.guid));
        char text[64] = "";
        if (sequence.name.empty())
            std::snprintf(text, sizeof(text), "%llX (%.1f s)", id, sequence.info.duration);
        const bool shared = !sequence.name.empty() && called[sequence.name] > 1;
        const bool byOwner =
            shared && !sequence.whose.empty() && calledOf[{sequence.name, sequence.whose}] == 1;
        if (shared && !byOwner) // A skin's own, which has the name of the hero's.
            std::snprintf(text, sizeof(text), " (%llX)", id);
        SequenceInfo info;
        if (sequence.group != Group::FullBody)
            info.name = (sequence.group == Group::Partial ? partialLabel_ : additiveLabel_) + ": ";
        info.name += sequence.name + text;
        if (byOwner) // One hero's clip and another's.
            info.name += " (" + sequence.whose + ")";
        info.startMs = 0;
        info.endMs = std::max(1, static_cast<i32>(std::lround(sequence.info.duration * 1000.0f)));
        info.nonLooping = sequence.once;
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
    const auto idle = std::ranges::find_if(sequences_, [](const Sequence& sequence) {
        return sequence.idle && sequence.group == Group::FullBody;
    });
    if (idle != sequences_.end())
        return static_cast<i32>(idle - sequences_.begin());
    u32 mostSets = 0;
    for (const Sequence& sequence : sequences_)
        if (sequence.group == Group::FullBody)
            mostSets = std::max(mostSets, sequence.sets);
    i32 best = -1;
    // An idle, then a clip that at least is not over at once; by how much it
    // moves and by how far it is from ending where it starts.
    std::tuple<bool, bool, f32> bestRank;
    for (usize s = 0; s < sequences_.size(); ++s) {
        const Sequence& sequence = sequences_[s];
        if (sequence.group != Group::FullBody || sequence.sets != mostSets)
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
        const std::tuple idling{!idles, !lasts, idles ? moves / count : open / count};
        if (best < 0 || idling < bestRank) {
            best = static_cast<i32>(s);
            bestRank = idling;
        }
    }
    return best;
}

OwAnimation::Playing OwAnimation::Read(i32 sequence) const {
    Playing out;
    out.sequence = sequence;
    ow::Parser parser;
    const Sequence& played = sequences_[static_cast<usize>(sequence)];
    if (auto clip = parser.parseClip(played.bytes))
        out.clip = std::move(*clip);
    for (ow::Track& track : out.clip.tracks) {
        const auto bone = boneById_.find(track.boneId);
        out.bones.push_back(bone == boneById_.end() ? -1 : bone->second);
        if (bone == boneById_.end() || track.boneId == kRootBone || !played.madeFor)
            continue;
        if (const auto from = played.madeFor->find(track.boneId))
            Retarget(track, played.madeFor->bones[*from].local,
                     bind_[static_cast<usize>(bone->second)], played.group == Group::Additive);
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
    if (const i32 under = Under(sequence); under >= 0) {
        const i32 length = std::max(
            1, static_cast<i32>(sequences_[static_cast<usize>(under)].info.duration * 1000.0f));
        SamplePlay(under, timeMs % length, pose);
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

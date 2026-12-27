#include "io/d4/d4_animation.h"

#include "whiteout/flakes/display.h"
#include "whiteout/flakes/pose_request.h"

#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/animation.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/skeleton.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <set>
#include <string_view>

namespace whiteout::flakes::io {

namespace d4 = ::whiteout::sno::d4;

namespace {

i32 Milliseconds(f32 seconds) {
    return static_cast<i32>(std::lround(seconds * 1000.0f));
}

Vector3f Lerp(const Vector3f& a, const Vector3f& b, f32 w) {
    return {a.x + (b.x - a.x) * w, a.y + (b.y - a.y) * w, a.z + (b.z - a.z) * w};
}

// Hamilton product a ⊗ b: b's rotation, then a's.
Quaternion Mul(const Quaternion& a, const Quaternion& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Vector3f Rotate(const Quaternion& q, const Vector3f& v) {
    const Quaternion p = Mul(Mul(q, {v.x, v.y, v.z, 0.0f}), {-q.x, -q.y, -q.z, q.w});
    return {p.x, p.y, p.z};
}

// @p a, then @p b (rotation and translation only: root motion has no scale).
d4::Prs Then(const d4::Prs& a, const d4::Prs& b) {
    d4::Prs out;
    out.q = Mul(b.q, a.q);
    const Vector3f t = Rotate(b.q, a.translation);
    out.translation = {t.x + b.translation.x, t.y + b.translation.y, t.z + b.translation.z};
    return out;
}

// A per-keyframe array at a fractional frame, held at its ends.
template <typename T, typename L>
T AtFrame(const std::vector<T>& keys, f32 frame, L lerp) {
    const f32 last = static_cast<f32>(keys.size() - 1);
    const f32 f = std::clamp(frame, 0.0f, last);
    const usize i = static_cast<usize>(f);
    const usize j = std::min(i + 1, keys.size() - 1);
    return lerp(keys[i], keys[j], f - static_cast<f32>(i));
}

/// The power whose animation an actor stands in.
constexpr std::string_view kRestName = "AnimKey_Neutral";

} // namespace

Matrix44f D4PrsMatrix(const d4::Prs& t) {
    const f32 x = t.q.x, y = t.q.y, z = t.q.z, w = t.q.w;
    // The column-vector rotation, transposed into rows below.
    const f32 r[3][3] = {
        {1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
        {2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)},
        {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)},
    };
    const f32 s[3] = {t.scale.x, t.scale.y, t.scale.z};
    Matrix44f m = Matrix44f::identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            m.data[i][j] = s[i] * r[j][i];
    m.data[3][0] = t.translation.x;
    m.data[3][1] = t.translation.y;
    m.data[3][2] = t.translation.z;
    return m;
}

D4Animation::~D4Animation() = default;

void D4Animation::SetSkeleton(const d4::Skeleton& skeleton) {
    nodes_.assign(1, Node{});
    seed_.assign(1, d4::Prs{});
    for (usize b = 0; b < skeleton.bones.size(); ++b) {
        const d4::Bone& bone = skeleton.bones[b];
        // `nLOD` reads signed: cloth's 65535 is -1, below LOD 0.
        nodes_.push_back({bone.parent + 1, bone.cloth || static_cast<i16>(bone.lod) < 0});
        seed_.push_back(bone.transformParentRel);
        nodeOfHash_.emplace(bone.hash, static_cast<i32>(b + 1));
    }
}

i32 D4Animation::ClipOf(const d4::Game& game, i32 snoId) {
    if (const auto it = clipBySno_.find(snoId); it != clipBySno_.end())
        return it->second;
    i32 index = -1;
    std::vector<std::string> issues;
    if (auto anim = game.animation(snoId, &issues); anim && !anim->permutations.empty()) {
        const sno::TocEntry* entry = game.find(snoId);
        index = static_cast<i32>(clips_.size());
        clips_.push_back({entry ? entry->name : std::to_string(snoId),
                          std::make_shared<const d4::Animation>(std::move(*anim))});
    }
    for (const std::string& issue : issues)
        std::fprintf(stderr, "[d4] animation %d: %s\n", snoId, issue.c_str());
    clipBySno_.emplace(snoId, index);
    return index;
}

std::shared_ptr<D4Animation> D4Animation::ForActor(const d4::Game& game, const d4::Actor& actor,
                                                   const d4::Skeleton& skeleton, std::optional<i32> weaponClass,
                                                   bool restOnly) {
    std::shared_ptr<D4Animation> out(new D4Animation());
    out->SetSkeleton(skeleton);
    std::set<std::string> listed;
    std::vector<std::optional<d4::AnimSet>> sets;
    for (const i32 snoId : actor.animSets)
        sets.push_back(game.animSet(snoId));
    // Last set to first, each under each of its weapon classes (else 0): an
    // earlier set's entry wins.
    for (usize s = sets.size(); s-- > 0;) {
        if (!sets[s])
            continue;
        const d4::AnimSet& set = *sets[s];
        out->anyType2_ = out->anyType2_ || set.type == 2;
        if (set.mountType != -1)
            continue;
        const std::vector<i32> classes = set.weaponClasses.empty() ? std::vector<i32>{0} : set.weaponClasses;
        for (const i32 wc : classes)
            for (const d4::BlendOverride& o : set.blendOverrides)
                if (o.from != -1 && o.to != -1)
                    out->overrides_[{wc, set.type, o.from, o.to}] = o.time;
    }
    // The weapon class's sets first, each part in the actor's order.
    std::vector<usize> order;
    const auto lists = [&](usize s) {
        const std::vector<i32>& wc = sets[s]->weaponClasses;
        return wc.empty() ? *weaponClass == 0 : std::find(wc.begin(), wc.end(), *weaponClass) != wc.end();
    };
    for (const bool first : {true, false})
        for (usize s = 0; s < sets.size(); ++s)
            if (sets[s] && (!weaponClass || lists(s)) == first)
                order.push_back(s);
    const bool female = actor.gender == 1;
    struct Listed {
        usize set;
        const d4::AnimSetEntry* entry;
        i32 anim;
        i32 rank = 0; ///< How soon @p restOnly takes it
    };
    std::vector<Listed> entries;
    for (const usize s : order)
        for (const d4::AnimSetEntry& e : sets[s]->entries)
            // `snoFemaleOverrideAnim` [by name].
            if (const i32 anim = female && e.femaleAnim >= 0 ? e.femaleAnim : e.anim; anim >= 0)
                entries.push_back({s, &e, anim});
    if (restOnly) {
        for (Listed& l : entries) {
            const sno::TocEntry* clip = l.entry->powerName.empty() ? game.find(l.anim) : nullptr;
            const std::string name = clip ? std::string(clip->name) : l.entry->powerName;
            l.rank = name == kRestName ? 0 : name.find("tand") != std::string::npos ? 1 : 2;
        }
        std::stable_sort(entries.begin(), entries.end(),
                         [](const Listed& a, const Listed& b) { return a.rank < b.rank; });
    }
    for (const Listed& l : entries) {
        const i32 clip = out->ClipOf(game, l.anim);
        if (clip < 0)
            continue;
        const sno::TocEntry* setEntry = game.find(actor.animSets[l.set]);
        const std::vector<i32>& classes = sets[l.set]->weaponClasses;
        Sequence seq;
        seq.clip = out->clips_[static_cast<usize>(clip)].name;
        seq.name = l.entry->powerName.empty() ? seq.clip : l.entry->powerName;
        if (!listed.insert(seq.name).second && setEntry)
            seq.name += " (" + setEntry->name + ")";
        seq.set = static_cast<i32>(l.set);
        seq.power = l.entry->power;
        seq.weaponClass = classes.empty() ? 0 : classes.front();
        seq.anim = static_cast<u32>(clip);
        out->sequences_.push_back(std::move(seq));
        if (restOnly)
            break;
    }
    if (out->sequences_.empty())
        return nullptr;
    out->variant_.assign(out->sequences_.size(), 0);
    out->bindings_.resize(out->sequences_.size());
    out->boundVariant_.assign(out->sequences_.size(), -1);
    std::fprintf(stderr, "[d4] %zu anim sets: %zu sequences over %zu animations\n", actor.animSets.size(),
                 out->sequences_.size(), out->clips_.size());
    return out;
}

std::shared_ptr<D4Animation> D4Animation::ForClip(const d4::Game& game, i32 snoId, const d4::Skeleton& skeleton) {
    std::shared_ptr<D4Animation> out(new D4Animation());
    out->SetSkeleton(skeleton);
    const i32 clip = out->ClipOf(game, snoId);
    if (clip < 0)
        return nullptr;
    Sequence seq;
    seq.name = seq.clip = out->clips_[static_cast<usize>(clip)].name;
    seq.anim = static_cast<u32>(clip);
    out->sequences_.push_back(std::move(seq));
    out->variant_.assign(1, 0);
    out->bindings_.resize(1);
    out->boundVariant_.assign(1, -1);
    return out;
}

const D4Animation::Sequence* D4Animation::SequenceAt(i32 sequence) const {
    return sequence >= 0 && static_cast<usize>(sequence) < sequences_.size()
               ? &sequences_[static_cast<usize>(sequence)]
               : nullptr;
}

const d4::Permutation& D4Animation::Chosen(i32 sequence) const {
    const d4::Animation& anim = *clips_[sequences_[static_cast<usize>(sequence)].anim].anim;
    return anim.permutations[static_cast<usize>(Variant(sequence))];
}

const d4::Permutation* D4Animation::Played(i32 sequence) const {
    return SequenceAt(sequence) && VariantCount(sequence) > 0 ? &Chosen(sequence) : nullptr;
}

std::vector<const d4::Permutation*> D4Animation::AllPermutations() const {
    std::vector<const d4::Permutation*> out;
    for (const Clip& c : clips_)
        for (const d4::Permutation& p : c.anim->permutations)
            out.push_back(&p);
    return out;
}

i32 D4Animation::VariantCount(i32 sequence) const {
    const Sequence* seq = SequenceAt(sequence);
    return seq ? static_cast<i32>(clips_[seq->anim].anim->permutations.size()) : 0;
}

i32 D4Animation::Variant(i32 sequence) const {
    const i32 n = VariantCount(sequence);
    return n > 0 ? std::clamp(variant_[static_cast<usize>(sequence)], 0, n - 1) : 0;
}

void D4Animation::SetVariant(i32 sequence, i32 variant) {
    if (variant < 0 || variant >= VariantCount(sequence) || Variant(sequence) == variant)
        return;
    variant_[static_cast<usize>(sequence)] = variant;
    // Its length is the new permutation's.
    ++generation_;
}

void D4Animation::TakeChoices(const D4Animation& from) {
    travels_ = from.travels_;
    for (usize was = 0; was < from.sequences_.size(); ++was) {
        const i32 variant = from.Variant(static_cast<i32>(was));
        if (variant == 0)
            continue;
        const auto it = std::find_if(sequences_.begin(), sequences_.end(),
                                     [&](const Sequence& s) { return s.name == from.sequences_[was].name; });
        if (it != sequences_.end())
            SetVariant(static_cast<i32>(it - sequences_.begin()), variant);
    }
}

const std::string& D4Animation::ClipName(i32 sequence) const {
    static const std::string kNone;
    const Sequence* seq = SequenceAt(sequence);
    return seq ? seq->clip : kNone;
}

f32 D4Animation::Speed(i32 sequence) const {
    // Anim_BuildPlayRequest draws base + rand·spread, which this takes at its
    // middle; Anim_InitPlayRequest_q plays anything below 1e-6 at 0.001.
    const d4::Range& r = Chosen(sequence).speed;
    const f32 s = r.a + r.b * 0.5f;
    return s < 0.000001f ? 0.001f : s;
}

i32 D4Animation::DurationMs(i32 sequence) const {
    // A one-key pose has no length; the window needs one.
    return std::max(1, Milliseconds(Chosen(sequence).duration() / Speed(sequence)));
}

i32 D4Animation::BlendMs(i32 to, f32 seconds) const {
    // Clamped to the clip (fminf); a blend's progress runs at the play's speed
    // (Anim_TickChannel_q). Not above 0, it does not blend.
    const f32 clamped = std::min(seconds, Chosen(to).duration());
    return clamped > 0.0f ? Milliseconds(clamped / Speed(to)) : 0;
}

bool D4Animation::Loops(i32 sequence) const {
    // `ePlaybackMode` 2 loops and 0 plays once; by phase name, the
    // permutation's own (Anim_InitPlayRequest_q).
    const d4::Animation& anim = *clips_[sequences_[static_cast<usize>(sequence)].anim].anim;
    const i32 mode = anim.selectionOrder == 2 ? Chosen(sequence).phasePlaybackMode : anim.playbackMode;
    return mode == 2;
}

std::vector<SequenceInfo> D4Animation::SequenceTable() const {
    std::vector<SequenceInfo> out;
    out.reserve(sequences_.size());
    for (usize i = 0; i < sequences_.size(); ++i) {
        SequenceInfo info;
        info.name = sequences_[i].name;
        info.endMs = DurationMs(static_cast<i32>(i));
        info.nonLooping = !Loops(static_cast<i32>(i));
        out.push_back(std::move(info));
    }
    return out;
}

// Anim_StartPermutation, for a plain play: blended from the last output pose,
// frozen, over the incoming clip's curve.
TransitionPolicy D4Animation::Transitions() const {
    TransitionPolicy p;
    p.crossFade = true;
    p.style = TransitionStyle::Snapshot;
    p.blendInMs = 0;
    p.blendOutMs = 0;
    for (usize i = 0; i < sequences_.size(); ++i) {
        const d4::Permutation& perm = Chosen(static_cast<i32>(i));
        p.sequenceBlendInMs.push_back(BlendMs(static_cast<i32>(i), perm.blendTime));
        // Any other `eBlendCurve` is linear, as Anim_BlendCurveWeight reads it.
        p.sequenceBlendCurve.push_back(perm.blendCurve >= 0 && perm.blendCurve <= 3
                                           ? static_cast<BlendCurve>(perm.blendCurve)
                                           : BlendCurve::Linear);
    }
    // AnimSet_FindBlendTimeOverride_q looks under the shared weapon class,
    // unmounted, in type 2's table when some set has it, then type 0's. Type
    // 1's comes first only for an actor state the viewer does not have.
    const auto overrideFor = [&](i32 wc, i32 from, i32 to) -> const f32* {
        for (const i32 type : {2, 0}) {
            if (type == 2 && !anyType2_)
                continue;
            if (const auto it = overrides_.find({wc, type, from, to}); it != overrides_.end())
                return &it->second;
        }
        return nullptr;
    };
    for (usize i = 0; i < sequences_.size(); ++i) {
        const Sequence& a = sequences_[i];
        for (usize j = 0; j < sequences_.size(); ++j) {
            const Sequence& b = sequences_[j];
            const auto to = static_cast<i32>(j);
            // The same animation again does not blend when it says so, or when
            // the same permutation follows itself and that says so.
            if (a.anim == b.anim && (clips_[b.anim].anim->noReplayBlend ||
                                     (Variant(static_cast<i32>(i)) == Variant(to) && Chosen(to).noRestartBlend))) {
                p.pairBlendInMs.push_back({static_cast<i32>(i), to, 0});
                continue;
            }
            if (a.set < 0 || a.weaponClass != b.weaponClass)
                continue;
            if (const f32* seconds = overrideFor(a.weaponClass, a.power, b.power))
                p.pairBlendInMs.push_back({static_cast<i32>(i), to, BlendMs(to, *seconds)});
        }
    }
    return p;
}

i32 D4Animation::Rest() const {
    if (sequences_.size() == 1 && sequences_[0].set < 0)
        return 0;
    for (usize i = 0; i < sequences_.size(); ++i)
        if (sequences_[i].name == kRestName)
            return static_cast<i32>(i);
    return -1;
}

const std::vector<i32>& D4Animation::BindingOf(i32 sequence) const {
    const usize s = static_cast<usize>(sequence);
    if (boundVariant_[s] != Variant(sequence)) {
        // By hash (Anim_BuildBoneMapByHash); a bone the skeleton lacks binds nothing.
        const d4::Permutation& perm = Chosen(sequence);
        std::vector<i32>& binding = bindings_[s];
        binding.assign(perm.boneHashes.size(), -1);
        for (usize k = 0; k < perm.boneHashes.size(); ++k)
            if (const auto it = nodeOfHash_.find(perm.boneHashes[k]); it != nodeOfHash_.end())
                if (!nodes_[static_cast<usize>(it->second)].holds)
                    binding[k] = it->second;
        boundVariant_[s] = Variant(sequence);
    }
    return bindings_[s];
}

d4::Prs D4Animation::RootMotion(i32 sequence, f32 seconds, i32 elapsedMs, bool looping) const {
    const d4::Permutation& perm = Chosen(sequence);
    const auto at = [&](f32 t) {
        d4::Prs m;
        const f32 frame = t * perm.fps;
        if (!perm.nonlinearOffset.empty())
            m.translation = AtFrame(perm.nonlinearOffset, frame, Lerp);
        else
            m.translation = {perm.avgVelocity.x * t, perm.avgVelocity.y * t, perm.avgVelocity.z * t};
        if (!perm.facingYaw.empty()) {
            // Radians, counter-clockwise about +Z (a left turn ends at +pi/2).
            const f32 yaw =
                AtFrame(perm.facingYaw, frame, [](f32 a, f32 b, f32 w) { return a + (b - a) * w; });
            m.q = {0.0f, 0.0f, std::sin(yaw * 0.5f), std::cos(yaw * 0.5f)};
        }
        return m;
    };
    d4::Prs m = at(seconds);
    const i32 durationMs = DurationMs(sequence);
    if (!looping || durationMs <= 1 || elapsedMs < durationMs)
        return m;
    // Each whole loop starts where the last one ended [inferred: the arrays
    // are relative to the clip's start].
    const d4::Prs end = at(perm.duration());
    for (i32 k = std::min(elapsedMs / durationMs, 100000); k > 0; --k)
        m = Then(m, end);
    return m;
}

bool D4Animation::SamplePlay(const ClipRef& play, std::vector<d4::Prs>& locals) const {
    const Sequence* seq = SequenceAt(play.sequence);
    if (!seq)
        return false;
    const d4::Animation& anim = *clips_[seq->anim].anim;
    const usize variant = static_cast<usize>(Variant(play.sequence));
    std::vector<std::string> issues;
    const auto curves = anim.curves(variant, &issues);
    if (!curves)
        return false;
    const d4::Permutation& perm = anim.permutations[variant];
    const f32 seconds =
        std::clamp(static_cast<f32>(play.timeMs) / 1000.0f * Speed(play.sequence), 0.0f, perm.duration());
    thread_local std::vector<d4::SampledBone> sampled;
    d4::samplePermutation(perm, *curves, seconds, sampled);
    const std::vector<i32>& binding = BindingOf(play.sequence);
    for (usize k = 0; k < binding.size() && k < sampled.size(); ++k)
        if (binding[k] > 0)
            locals[static_cast<usize>(binding[k])] = sampled[k].prs;
    if (travels_)
        locals[0] = RootMotion(play.sequence, seconds, play.elapsedMs, play.loop);
    return true;
}

bool D4Animation::Pose(const PoseRequest& req, std::vector<Matrix44f>& worlds) const {
    const std::span<const ClipRef> plays = req.clips;
    if (plays.empty() || sequences_.empty())
        return false;
    // Newest first; the first at full weight hides everything older. Fold from
    // it toward the newest, each over the pose so far by its weight.
    usize base = plays.size() - 1;
    for (usize k = 0; k < plays.size(); ++k)
        if (plays[k].weight >= 1.0f) {
            base = k;
            break;
        }
    std::vector<d4::Prs> locals = seed_;
    bool any = SamplePlay(plays[base], locals);
    std::vector<d4::Prs> next;
    for (usize k = base; k-- > 0;) {
        next = seed_;
        if (!SamplePlay(plays[k], next))
            continue;
        if (!any) {
            locals.swap(next);
            any = true;
            continue;
        }
        const f32 w = std::clamp(plays[k].weight, 0.0f, 1.0f);
        for (usize n = 0; n < locals.size(); ++n)
            locals[n] = d4::blendPrs(locals[n], next[n], w);
    }
    if (!any)
        return false;
    // Bone worlds compose as the game's do; node 0 (root motion) places them.
    thread_local std::vector<d4::Prs> boneWorlds;
    boneWorlds.assign(nodes_.size(), d4::Prs{});
    worlds.assign(nodes_.size(), Matrix44f::identity());
    worlds[0] = D4PrsMatrix(locals[0]);
    for (usize n = 1; n < nodes_.size(); ++n) {
        const i32 p = nodes_[n].parent;
        boneWorlds[n] = p > 0 && static_cast<usize>(p) < n ? d4::composeWorld(boneWorlds[static_cast<usize>(p)], locals[n])
                                                           : locals[n];
        d4::Prs skin = boneWorlds[n];
        const f32 s = d4::skinScale(skin);
        skin.scale = {s, s, s};
        worlds[n] = D4PrsMatrix(skin) * worlds[0];
    }
    return true;
}

} // namespace whiteout::flakes::io

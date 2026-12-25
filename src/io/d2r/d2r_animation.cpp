#include "io/d2r/d2r_animation.h"

#include "io/d2r/d2r_asset_cache.h"
#include "io/d2r/d2r_paths.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/pose_request.h"

#include <whiteout/models/d2r/animation.h>
#include <whiteout/models/d2r/state_machine.h>
#include <whiteout/models/d2r/unit.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>

namespace whiteout::flakes::io {

namespace d2r = ::whiteout::models::d2r;

namespace {

bool SameIgnoringCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size())
        return false;
    for (usize i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

// Granny's accumulation of two controls, normalised: positions and scale/shear
// by weight, orientations summed on the same side of the sphere, then made unit.
void Blend(d2r::BoneTransform& a, const d2r::BoneTransform& b, f32 w) {
    a.flags |= b.flags;
    a.position = {a.position.x + (b.position.x - a.position.x) * w,
                  a.position.y + (b.position.y - a.position.y) * w,
                  a.position.z + (b.position.z - a.position.z) * w};
    const Quaternion& p = a.orientation;
    const Quaternion& q = b.orientation;
    const f32 side = (p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w) < 0.0f ? -w : w;
    Quaternion r{p.x * (1.0f - w) + q.x * side, p.y * (1.0f - w) + q.y * side,
                 p.z * (1.0f - w) + q.z * side, p.w * (1.0f - w) + q.w * side};
    const f32 len = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    if (len > 0.0f)
        r = {r.x / len, r.y / len, r.z / len, r.w / len};
    a.orientation = r;
    for (usize i = 0; i < a.scaleShear.size(); ++i)
        a.scaleShear[i] += (b.scaleShear[i] - a.scaleShear[i]) * w;
}

// `PMODE_TOWNNEUTRAL` -> `Townneutral`: the Barbarian's player modes are named
// only by their entry, where every other class writes `_name` (`TownNeutral`).
std::string EntryLabel(std::string_view entry) {
    constexpr std::string_view kMode = "PMODE_";
    if (entry.size() > kMode.size() && entry.substr(0, kMode.size()) == kMode)
        entry.remove_prefix(kMode.size());
    std::string out;
    bool start = true;
    for (const char c : entry) {
        if (c == '_') {
            start = true;
            continue;
        }
        const auto u = static_cast<unsigned char>(c);
        out += static_cast<char>(start ? std::toupper(u) : std::tolower(u));
        start = false;
    }
    return out;
}

// The most common of @p values; @p fallback when there are none.
i32 MostCommon(const std::vector<i32>& values, i32 fallback) {
    std::map<i32, u32> counts;
    for (const i32 v : values)
        ++counts[v];
    i32 best = fallback;
    u32 most = 0;
    for (const auto& [v, n] : counts)
        if (n > most) {
            best = v;
            most = n;
        }
    return best;
}

i32 Milliseconds(f32 seconds) {
    return static_cast<i32>(std::lround(seconds * 1000.0f));
}

} // namespace

Matrix44f D2rLocalMatrix(const d2r::BoneTransform& t) {
    using F = d2r::BoneTransform::Flags;
    // Row vectors (p' = p * M), as the stored inverse worlds are: the rows are
    // the rotated axes, then scale/shear goes first.
    f32 r[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    if (t.flags & F::HasOrientation) {
        const f32 x = t.orientation.x, y = t.orientation.y, z = t.orientation.z,
                  w = t.orientation.w;
        r[0][0] = 1.0f - 2.0f * (y * y + z * z);
        r[0][1] = 2.0f * (x * y + z * w);
        r[0][2] = 2.0f * (x * z - y * w);
        r[1][0] = 2.0f * (x * y - z * w);
        r[1][1] = 1.0f - 2.0f * (x * x + z * z);
        r[1][2] = 2.0f * (y * z + x * w);
        r[2][0] = 2.0f * (x * z + y * w);
        r[2][1] = 2.0f * (y * z - x * w);
        r[2][2] = 1.0f - 2.0f * (x * x + y * y);
    }
    Matrix44f m = Matrix44f::identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            if (t.flags & F::HasScaleShear) {
                f32 s = 0.0f;
                for (int k = 0; k < 3; ++k)
                    s += t.scaleShear[static_cast<usize>(i * 3 + k)] * r[k][j];
                m.data[i][j] = s;
            } else {
                m.data[i][j] = r[i][j];
            }
        }
    if (t.flags & F::HasPosition) {
        m.data[3][0] = t.position.x;
        m.data[3][1] = t.position.y;
        m.data[3][2] = t.position.z;
    }
    return m;
}

D2rAnimation::~D2rAnimation() = default;

std::shared_ptr<D2rAnimation> D2rAnimation::Load(const d2r::UnitDefinition& unit,
                                                 const d2r::Skeleton& skeleton,
                                                 D2rAssetCache& cache) {
    if (unit.stateMachinePath.empty())
        return nullptr;
    auto machine = cache.StateMachine(unit.stateMachinePath);
    if (!machine)
        return nullptr;
    std::shared_ptr<D2rAnimation> anim(new D2rAnimation());
    anim->machine_ = machine;
    // Every set the machine names is read now; their curves stay packed until
    // a clip first plays (the Barbarian's own set has 481 clips).
    for (const std::string& path : machine->animationsPaths())
        if (auto set = cache.Animations(path))
            anim->sets_.push_back({D2rGamePathKey(path), std::move(set)});
    if (anim->sets_.empty())
        return nullptr;

    u32 missing = 0;
    for (const d2r::StateMachineClip& clip : machine->clips) {
        const std::string key = D2rGamePathKey(clip.animationsPath());
        i32 set = -1, index = -1;
        for (usize s = 0; s < anim->sets_.size(); ++s)
            if (anim->sets_[s].key == key)
                set = static_cast<i32>(s);
        if (set >= 0)
            if (const auto found = anim->sets_[static_cast<usize>(set)].clips->find(clip.animation))
                index = static_cast<i32>(*found);
        missing += index < 0 ? 1 : 0;
        anim->clipSet_.push_back(index < 0 ? -1 : set);
        anim->clipIndex_.push_back(index);
    }

    for (const d2r::Bone& bone : skeleton.bones) {
        anim->boneNames_.push_back(bone.name);
        anim->rest_.push_back(bone.local);
    }
    for (const d2r::AnimationState& state : machine->states) {
        // D2R looks a layer's state up by a hash of its lower-cased name.
        const bool layer =
            std::any_of(unit.layerStates.begin(), unit.layerStates.end(),
                        [&](const std::string& s) { return SameIgnoringCase(s, state.name); });
        anim->layerState_.push_back(layer ? 1 : 0);
    }
    anim->clipChoice_.assign(machine->states.size(), 0);
    for (const char* cls : d2r::kWeaponClasses) {
        for (usize s = 0; s < machine->states.size(); ++s) {
            if (anim->layerState_[s] || !machine->states[s].clipsFor(cls))
                continue;
            // Bound explicitly: the `hth` fallback does not offer a class.
            if (!anim->ClipsOf(s, cls).empty()) {
                anim->classes_.emplace_back(cls);
                break;
            }
        }
    }
    anim->weaponClass_ = anim->DefaultWeaponClass();
    anim->bindings_.resize(anim->sets_.size());
    anim->bound_.resize(anim->sets_.size());
    for (usize s = 0; s < anim->sets_.size(); ++s) {
        anim->bindings_[s].resize(anim->sets_[s].clips->clips().size());
        anim->bound_[s].assign(anim->sets_[s].clips->clips().size(), 0);
    }
    anim->Rebuild();
    std::fprintf(stderr,
                 "[d2r] '%s': %zu states, %zu sets, %u of %zu named clips not shipped, %zu weapon "
                 "classes\n",
                 machine->name.c_str(), machine->states.size(), anim->sets_.size(), missing,
                 machine->clips.size(), anim->classes_.size());
    return anim;
}

std::vector<D2rAnimation::ClipId> D2rAnimation::ClipsOf(usize state,
                                                        std::string_view weaponClass) const {
    const d2r::AnimationState& st = machine_->states[state];
    // A class the state does not bind plays its `hth` clips (a 1hs Barbarian
    // still dies): an assumption, D2R's own fallback was not read.
    const std::vector<std::string>* names = st.clipsFor(weaponClass);
    if (!names)
        names = st.clipsFor("hth");
    std::vector<ClipId> out;
    if (!names)
        return out;
    for (const std::string& name : *names) {
        const d2r::StateMachineClip* clip = machine_->clip(name);
        if (!clip)
            continue;
        const usize c = static_cast<usize>(clip - machine_->clips.data());
        if (clipIndex_[c] >= 0)
            out.push_back({static_cast<u32>(clipSet_[c]), static_cast<u32>(clipIndex_[c])});
    }
    return out;
}

std::string D2rAnimation::StateName(usize state) const {
    const d2r::AnimationState& st = machine_->states[state];
    if (!st.name.empty())
        return st.name;
    if (!st.entryName.empty())
        return EntryLabel(st.entryName);
    return "State " + std::to_string(st.stateId);
}

std::string D2rAnimation::DefaultWeaponClass() const {
    // The class `Neutral` is bound for, `hth` first: 22 monsters bind their
    // states to a weapon (the Goatman's to 2hs), some with only Death and Dead
    // on hth.
    for (usize s = 0; s < machine_->states.size(); ++s) {
        if (layerState_[s] || !SameIgnoringCase(StateName(s), "Neutral"))
            continue;
        for (const std::string& cls : classes_)
            if (cls == "hth" && machine_->states[s].clipsFor(cls) && !ClipsOf(s, cls).empty())
                return cls;
        for (const std::string& cls : classes_)
            if (machine_->states[s].clipsFor(cls) && !ClipsOf(s, cls).empty())
                return cls;
    }
    if (classes_.empty() || std::find(classes_.begin(), classes_.end(), "hth") != classes_.end())
        return "hth";
    return classes_.front();
}

void D2rAnimation::Rebuild() {
    sequences_.clear();
    const auto& states = machine_->states;
    for (const u8 layers : {u8{0}, u8{1}}) {
        for (usize s = 0; s < states.size(); ++s) {
            if (layerState_[s] != layers)
                continue;
            Sequence seq;
            seq.clips = ClipsOf(s, weaponClass_);
            if (seq.clips.empty())
                continue;
            seq.group = layers ? Group::Layer : Group::State;
            seq.name = layers ? layerLabel_ + ": " + StateName(s) : StateName(s);
            seq.state = static_cast<i32>(s);
            seq.loops = states[s].loopCount == 0;
            sequences_.push_back(std::move(seq));
        }
    }
    // The clips no state binds, for any class (Fallen's `sequence`).
    std::vector<std::vector<u8>> named(sets_.size());
    for (usize s = 0; s < sets_.size(); ++s)
        named[s].assign(sets_[s].clips->clips().size(), 0);
    for (const d2r::AnimationState& st : states)
        for (const auto& [cls, names] : st.bindings)
            for (const std::string& name : names)
                if (const d2r::StateMachineClip* clip = machine_->clip(name)) {
                    const usize c = static_cast<usize>(clip - machine_->clips.data());
                    if (clipIndex_[c] >= 0)
                        named[static_cast<usize>(clipSet_[c])][static_cast<usize>(clipIndex_[c])] =
                            1;
                }
    for (usize s = 0; s < sets_.size(); ++s) {
        const auto& clips = sets_[s].clips->clips();
        for (usize c = 0; c < clips.size(); ++c) {
            if (named[s][c])
                continue;
            Sequence seq;
            seq.group = Group::Other;
            seq.name = otherLabel_ + ": " + clips[c].name;
            seq.clips = {{static_cast<u32>(s), static_cast<u32>(c)}};
            // No state to say: the clip's own loop count, 0 looping.
            seq.loops = clips[c].defaultLoopCount == 0;
            sequences_.push_back(std::move(seq));
        }
    }
    ++generation_;
}

bool D2rAnimation::SetWeaponClass(std::string_view weaponClass) {
    if (weaponClass == weaponClass_)
        return true;
    if (std::find(classes_.begin(), classes_.end(), weaponClass) == classes_.end())
        return false;
    weaponClass_ = std::string(weaponClass);
    Rebuild();
    return true;
}

void D2rAnimation::SetGroupLabels(std::string_view otherClips, std::string_view layers) {
    if (otherClips == otherLabel_ && layers == layerLabel_)
        return;
    otherLabel_ = std::string(otherClips);
    layerLabel_ = std::string(layers);
    Rebuild();
}

const D2rAnimation::Sequence* D2rAnimation::SequenceAt(i32 index) const {
    return index >= 0 && static_cast<usize>(index) < sequences_.size()
               ? &sequences_[static_cast<usize>(index)]
               : nullptr;
}

D2rAnimation::ClipId D2rAnimation::Chosen(i32 sequence) const {
    const Sequence& seq = sequences_[static_cast<usize>(sequence)];
    if (seq.state < 0)
        return seq.clips.front();
    const i32 choice = clipChoice_[static_cast<usize>(seq.state)];
    return seq
        .clips[static_cast<usize>(std::clamp(choice, 0, static_cast<i32>(seq.clips.size()) - 1))];
}

std::vector<std::string> D2rAnimation::ClipNames(i32 sequence) const {
    std::vector<std::string> out;
    if (const Sequence* seq = SequenceAt(sequence))
        for (const ClipId id : seq->clips)
            out.push_back(sets_[id.set].clips->clips()[id.clip].name);
    return out;
}

std::string D2rAnimation::TimelineKey(i32 sequence) const {
    const Sequence* seq = SequenceAt(sequence);
    if (!seq || seq->clips.empty() || !machine_)
        return {};
    const ClipId id = Chosen(sequence);
    for (usize c = 0; c < machine_->clips.size() && c < clipSet_.size(); ++c) {
        if (clipSet_[c] != static_cast<i32>(id.set) || clipIndex_[c] != static_cast<i32>(id.clip))
            continue;
        const models::d2r::StateMachineClip& clip = machine_->clips[c];
        return D2rGamePathKey(clip.timelinesPath()) + "|" + D2rGamePathKey(clip.timelineName());
    }
    return {};
}

i32 D2rAnimation::DurationMs(i32 sequence) const {
    const Sequence* seq = SequenceAt(sequence);
    if (!seq || seq->clips.empty())
        return 0;
    return static_cast<i32>(std::lround(Duration(Chosen(sequence)) * 1000.0f));
}

std::vector<std::string> D2rAnimation::TimelinesPaths() const {
    std::vector<std::string> out;
    if (!machine_)
        return out;
    for (const models::d2r::StateMachineClip& clip : machine_->clips) {
        const std::string path = D2rGamePathKey(clip.timelinesPath());
        if (std::find(out.begin(), out.end(), path) == out.end())
            out.push_back(path);
    }
    return out;
}

i32 D2rAnimation::ClipChoice(i32 sequence) const {
    const Sequence* seq = SequenceAt(sequence);
    if (!seq || seq->state < 0)
        return 0;
    return std::clamp(clipChoice_[static_cast<usize>(seq->state)], 0,
                      static_cast<i32>(seq->clips.size()) - 1);
}

void D2rAnimation::SetClipChoice(i32 sequence, i32 choice) {
    const Sequence* seq = SequenceAt(sequence);
    if (!seq || seq->state < 0 || choice < 0 || static_cast<usize>(choice) >= seq->clips.size() ||
        clipChoice_[static_cast<usize>(seq->state)] == choice)
        return;
    clipChoice_[static_cast<usize>(seq->state)] = choice;
    // Its duration is the new clip's.
    ++generation_;
}

void D2rAnimation::TakeChoices(const D2rAnimation& other) {
    if (machine_ == other.machine_)
        clipChoice_ = other.clipChoice_;
}

f32 D2rAnimation::Duration(ClipId id) const {
    return sets_[id.set].clips->clips()[id.clip].duration;
}

std::vector<SequenceInfo> D2rAnimation::SequenceTable() const {
    std::vector<SequenceInfo> out;
    out.reserve(sequences_.size());
    for (usize i = 0; i < sequences_.size(); ++i) {
        SequenceInfo info;
        info.name = sequences_[i].name;
        info.startMs = 0;
        // A one-key pose (`dead`) has no length; the window needs one.
        info.endMs = std::max(1, Milliseconds(Duration(Chosen(static_cast<i32>(i)))));
        info.nonLooping = !sequences_[i].loops;
        out.push_back(std::move(info));
    }
    return out;
}

// A switch keeps the outgoing clip running at full weight while the incoming
// one ramps over it (TwoSlot): for two plays that is Granny's normalised sum
// of two controls, as D2R accumulates them (sub_140E008B0), and a play-once
// state that ends holds its last frame, where the game's machine would move
// on. The ramp is linear; D2R's ease curve was not read. Each pair of states
// takes the machine's own crossfade; a switch from a clip that is no state
// takes the most common crossfade into the incoming state.
TransitionPolicy D2rAnimation::Transitions() const {
    TransitionPolicy p;
    p.crossFade = true;
    p.style = TransitionStyle::TwoSlot;
    p.blendOutMs = 0;
    std::map<i32, i32> sequenceOfState;
    for (usize i = 0; i < sequences_.size(); ++i)
        if (sequences_[i].state >= 0)
            sequenceOfState[machine_->states[static_cast<usize>(sequences_[i].state)].stateId] =
                static_cast<i32>(i);
    std::vector<i32> all;
    std::map<i32, std::vector<i32>> into;
    for (const d2r::StateTransition& t : machine_->transitions) {
        const i32 ms = Milliseconds(t.crossfadeSeconds);
        all.push_back(ms);
        const auto from = sequenceOfState.find(t.from);
        const auto to = sequenceOfState.find(t.to);
        if (to == sequenceOfState.end())
            continue;
        into[to->second].push_back(ms);
        if (from != sequenceOfState.end())
            p.pairBlendInMs.push_back({from->second, to->second, ms});
    }
    p.blendInMs = MostCommon(all, 200);
    p.sequenceBlendInMs.assign(sequences_.size(), -1);
    for (const auto& [seq, values] : into)
        p.sequenceBlendInMs[static_cast<usize>(seq)] = MostCommon(values, p.blendInMs);
    return p;
}

i32 D2rAnimation::Rest() const {
    for (usize i = 0; i < sequences_.size(); ++i)
        if (sequences_[i].group == Group::State &&
            SameIgnoringCase(StateName(static_cast<usize>(sequences_[i].state)), "Neutral"))
            return static_cast<i32>(i);
    // Three units ship no clip their Neutral names (the Shadow Warrior, the
    // Shadow Master, the Valkyrie): the host picks.
    return -1;
}

i32 D2rAnimation::ModeOf(i32 sequence) const {
    constexpr i32 kNeutral = 1;
    const Sequence* seq = SequenceAt(sequence);
    if (!seq || seq->group != Group::State || seq->state < 0 ||
        static_cast<usize>(seq->state) >= machine_->states.size())
        return kNeutral;
    return machine_->states[static_cast<usize>(seq->state)].modeId;
}

const std::vector<i32>& D2rAnimation::BindingOf(ClipId id) const {
    if (!bound_[id.set][id.clip]) {
        // By exact name, as D2R binds (P4's reading); tracks the skeleton
        // lacks bind nothing.
        bindings_[id.set][id.clip] = sets_[id.set].clips->bind(id.clip, boneNames_);
        bound_[id.set][id.clip] = 1;
    }
    return bindings_[id.set][id.clip];
}

void D2rAnimation::Sample(ClipId id, f32 seconds, bool looping, i32 elapsedMs,
                          std::vector<d2r::BoneTransform>& pose) const {
    const d2r::AnimationSet& set = *sets_[id.set].clips;
    const d2r::Clip& clip = set.clips()[id.clip];
    const std::vector<i32>& binding = BindingOf(id);
    set.sample(id.clip, seconds, looping, binding, pose);

    // Granny's control builder (sub_140DFFEB0): mode 1 when the group's flags
    // have bit 1, else mode 2 from bit 4. Mode 2 zeroes bone 0 where it has a
    // track; the game then moves the unit by the extracted motion.
    const u32 flags = clip.rootAccumulation;
    const u32 mode = (flags & 1u) ? 1u : ((flags >> 1) & 2u);
    if (mode != 2 || pose.empty() || binding.empty() || binding[0] < 0)
        return;
    if (holdInPlace_) {
        pose[0].position = {0.0f, 0.0f, 0.0f};
        pose[0].orientation = {0.0f, 0.0f, 0.0f, 1.0f};
        return;
    }
    // Travelling: the root as sampled, and a looping clip carries what each
    // whole loop moved it.
    if (!looping || clip.duration <= 0.0f || elapsedMs <= 0)
        return;
    const i32 loops = static_cast<i32>(static_cast<f32>(elapsedMs) / 1000.0f / clip.duration);
    if (loops <= 0)
        return;
    const i32 rootTrack[1] = {binding[0]};
    d2r::BoneTransform ends[2] = {rest_[0], rest_[0]};
    set.sample(id.clip, 0.0f, false, rootTrack, std::span<d2r::BoneTransform>(&ends[0], 1));
    set.sample(id.clip, clip.duration, false, rootTrack,
               std::span<d2r::BoneTransform>(&ends[1], 1));
    const f32 n = static_cast<f32>(loops);
    pose[0].position = {pose[0].position.x + (ends[1].position.x - ends[0].position.x) * n,
                        pose[0].position.y + (ends[1].position.y - ends[0].position.y) * n,
                        pose[0].position.z + (ends[1].position.z - ends[0].position.z) * n};
}

bool D2rAnimation::SamplePlay(i32 sequence, i32 timeMs, i32 elapsedMs, bool looping,
                              std::vector<d2r::BoneTransform>& pose) const {
    const Sequence* seq = SequenceAt(sequence);
    if (!seq || seq->clips.empty())
        return false;
    if (seq->group == Group::Layer) {
        // Where D2R makes a layer additive was not found; it plays as an
        // ordinary clip over `Neutral`, on Neutral's own loop.
        if (const i32 rest = Rest(); rest >= 0) {
            const ClipId base = Chosen(rest);
            const f32 length = Duration(base);
            const f32 t =
                length > 0.0f ? std::fmod(static_cast<f32>(timeMs) / 1000.0f, length) : 0.0f;
            Sample(base, t, true, 0, pose);
        }
    }
    Sample(Chosen(sequence), static_cast<f32>(timeMs) / 1000.0f, looping, elapsedMs, pose);
    return true;
}

bool D2rAnimation::Pose(const PoseRequest& req, std::vector<d2r::BoneTransform>& pose) const {
    pose = rest_;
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
    bool any = SamplePlay(plays[base].sequence, plays[base].timeMs, plays[base].elapsedMs,
                          plays[base].loop, pose);
    std::vector<d2r::BoneTransform> next;
    for (usize k = base; k-- > 0;) {
        next = rest_;
        if (!SamplePlay(plays[k].sequence, plays[k].timeMs, plays[k].elapsedMs, plays[k].loop,
                        next))
            continue;
        if (!any) {
            pose.swap(next);
            any = true;
            continue;
        }
        const f32 w = std::clamp(plays[k].weight, 0.0f, 1.0f);
        for (usize b = 0; b < pose.size(); ++b)
            Blend(pose[b], next[b], w);
    }
    return any;
}

} // namespace whiteout::flakes::io

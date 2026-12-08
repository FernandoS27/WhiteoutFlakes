#include "m3a_export.h"

#include "m3_export.h"

#include "io/m3/m3_billboard.h"
#include "io/m3/m3_model_adapter.h"
#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/wem/anim/m3_math.h>
#include <whiteout/models/wem/converters.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <numbers>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace whiteout::flakes {
namespace {

namespace wm3 = ::whiteout::m3;
namespace wem = ::whiteout::models::wem;
using Stc = wm3::SubTrackContainer;

constexpr u16 kNoBone = 0xFFFFu;
/// "A track answers this property", and "this file's own track does"
/// (reference_m3_animref_bound_bit).
constexpr u16 kBound = 0x6u;
constexpr u32 kSlotEvent = 0;
/// The grid a solved bone is sampled on, beside every key its clip has: the 30
/// frames a second the game's own clips are keyed at.
constexpr f64 kGridMs = 1000.0 / 30.0;
/// The links every state the converter writes carries (`m3_track_sink.h`).
constexpr std::array<u8, 16> kStateLinks = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                            0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00};

enum Channel : u32 { kT, kR, kS, kV, kChannels };

bool Bound(u32 id) {
    return id != 0 && id != 0xFFFFFFFFu;
}

u32 IdOf(const wm3::Bone& bone, u32 channel) {
    switch (channel) {
    case kT: return bone.position.animId;
    case kR: return bone.rotation.animId;
    case kS: return bone.scale.animId;
    default: return bone.visibility.animId;
    }
}

u16 InterpOf(const wm3::Bone& bone, u32 channel) {
    switch (channel) {
    case kT: return bone.position.interpType;
    case kR: return bone.rotation.interpType;
    case kS: return bone.scale.interpType;
    default: return bone.visibility.interpType;
    }
}

/// A name as the file holds it, the NUL its count includes gone.
std::string NameOf(const wm3::Bone& bone) {
    return std::string(bone.name.c_str());
}

void ClearTracks(wm3::SubTrackContainer& stc) {
    stc.animIds.clear();
    stc.animRefs.clear();
    stc.sdev.clear();
    stc.sd2v.clear();
    stc.sd3v.clear();
    stc.sd4q.clear();
    stc.sdcc.clear();
    stc.sdr3.clear();
    stc.sdu8.clear();
    stc.sds6.clear();
    stc.sdu6.clear();
    stc.sds3.clear();
    stc.sdu3.clear();
    stc.sdfg.clear();
    stc.sdmb.clear();
}

template <class F>
void WithRef(wm3::Bone& bone, u32 channel, F&& f) {
    switch (channel) {
    case kT: f(bone.position); break;
    case kR: f(bone.rotation); break;
    case kS: f(bone.scale); break;
    default: f(bone.visibility); break;
    }
}

/// Parents precede children; one stated after its child is a root, as the
/// adapter reads it.
i32 ParentOf(const wm3::Model& model, std::size_t bone) {
    const u16 p = model.bones[bone].parentIndex;
    return p != kNoBone && p < bone ? static_cast<i32>(p) : -1;
}

Matrix44f InverseBindOf(const wm3::Model& model, std::size_t bone) {
    return bone < model.initialReference.size() ? model.initialReference[bone].matrix : Matrix44f::identity();
}

/// `M3ComposeLocal`: the engine's local, rows scaled and the translation last.
Matrix44f ComposeLocal(const Vector3f& t, const Quaternion& q, const Vector3f& s) {
    Matrix44f m = io::M3RotationRows(q);
    const f32 sc[3] = {s.x, s.y, s.z};
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            m.data[r][c] *= sc[r];
    m.data[3][0] = t.x;
    m.data[3][1] = t.y;
    m.data[3][2] = t.z;
    return m;
}

Vector3f RowOf(const Matrix44f& m, i32 r) {
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}

struct Trs {
    Vector3f t{0, 0, 0};
    Quaternion q{0, 0, 0, 1};
    Vector3f s{1, 1, 1};
};

/// The local @p m is: the rows' lengths its scale, the rows squared up its
/// rotation, a mirror carried by the third axis. A collapsed axis has no
/// direction, so it keeps @p turn.
Trs Decompose(const Matrix44f& m, const Quaternion& turn) {
    Trs out;
    out.t = RowOf(m, 3);
    const Vector3f r0 = RowOf(m, 0), r1 = RowOf(m, 1), r2 = RowOf(m, 2);
    const f32 sx = r0.length(), sy = r1.length(), sz = r2.length();
    out.s = {sx, sy, sz};
    out.q = turn;
    constexpr f32 kCollapsed = 1e-8f;
    if (sx < kCollapsed || sy < kCollapsed || sz < kCollapsed)
        return out;
    const Vector3f u0 = r0 * (1.0f / sx);
    Vector3f u1 = r1 - u0 * u0.dot(r1);
    const f32 along = u1.length();
    if (along < kCollapsed)
        return out;
    u1 = u1 * (1.0f / along);
    const Vector3f u2 = cross(u0, u1);
    if (u2.dot(r2) < 0.0f)
        out.s.z = -sz;
    Matrix44f basis = Matrix44f::identity();
    const Vector3f rows[3] = {u0, u1, u2};
    for (i32 r = 0; r < 3; ++r) {
        basis.data[r][0] = rows[r].x;
        basis.data[r][1] = rows[r].y;
        basis.data[r][2] = rows[r].z;
    }
    out.q = io::M3QuatFromRows(basis);
    return out;
}

f32 VectorGap(const Vector3f& a, const Vector3f& b) {
    return std::max({std::fabs(a.x - b.x), std::fabs(a.y - b.y), std::fabs(a.z - b.z)});
}

/// How far apart two rotations play: their bases' widest element, the raw
/// lerp's sag included.
f32 TurnGap(const Quaternion& a, const Quaternion& b) {
    const Matrix44f ma = io::M3RotationRows(a), mb = io::M3RotationRows(b);
    f32 gap = 0.0f;
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            gap = std::max(gap, std::fabs(ma.data[r][c] - mb.data[r][c]));
    return gap;
}

bool MatricesNear(const Matrix44f& a, const Matrix44f& b, f32 basis, f32 length) {
    for (i32 r = 0; r < 4; ++r)
        for (i32 c = 0; c < 3; ++c)
            if (std::fabs(a.data[r][c] - b.data[r][c]) > (r == 3 ? length : basis))
                return false;
    return true;
}

Vector3f Mix(const Vector3f& a, const Vector3f& b, f32 f) {
    return a + (b - a) * f;
}

/// The kept samples: the first, the last, and between them as few as keep
/// every sample @p within of the line between the two kept around it.
template <class Within, class SpanOk>
std::vector<std::size_t> Thin(std::span<const i32> times, Within within, SpanOk spanOk) {
    std::vector<std::size_t> kept;
    if (times.empty())
        return kept;
    kept.push_back(0);
    std::size_t i = 0;
    while (i + 1 < times.size()) {
        std::size_t j = i + 1;
        while (j + 1 < times.size() && spanOk(i, j + 1)) {
            const f32 span = static_cast<f32>(times[j + 1] - times[i]);
            bool holds = true;
            for (std::size_t k = i + 1; k <= j && holds; ++k)
                holds = within(i, j + 1, k, static_cast<f32>(times[k] - times[i]) / span);
            if (!holds)
                break;
            ++j;
        }
        kept.push_back(j);
        i = j;
    }
    return kept;
}

/// What a written track plays at @p time, inside its keys.
template <class T, class Lerp>
T Play(const wm3::AnimBlock<T>& block, i32 time, Lerp lerp) {
    const wem::M3KeySpan at = wem::M3LocateKey(block.timestamps, time, false, true);
    if (!at.valid)
        return T{};
    return at.i0 == at.i1 ? block.keys[at.i0] : lerp(block.keys[at.i0], block.keys[at.i1], at.frac);
}

/// One `.m3a` being made.
class Retargeter {
public:
    Retargeter(const wm3::Model& ours, const wm3::Model& target, bool globalLoops, const M3aKeyTolerance& tolerance)
        : ours_(ours), target_(target), globalLoops_(globalLoops), tolerance_(tolerance) {}

    M3aRetarget Run();

private:
    enum class Fate : u8 { Rest, Copied, Rebuilt };

    /// One container of the sequence being written.
    struct Out {
        Stc stc;
        std::vector<std::pair<u32, u32>> pairs;
    };

    void Match();
    void Judge();
    void Influencers();
    void Sequence(std::size_t s);
    std::vector<Matrix44f> Pose(io::M3ModelAdapter& adapter, std::size_t s, i32 time, bool loop) const;
    /// @p from's block @p ref, copied into @p to under @p id.
    void CopyTrack(const Stc& from, u32 ref, Out& to, u32 id);
    void Drive(std::size_t t, u32 channel, u16 interp);
    void Unbound(std::size_t t, u32 channel) {
        unbound_.insert(t * kChannels + channel);
    }
    void SolveFlags(wm3::Model& file) const;

    const wm3::Model& ours_;
    const wm3::Model& target_;
    bool globalLoops_;
    M3aKeyTolerance tolerance_;
    f32 length_ = 1e-4f;

    std::vector<i32> matchOf_;  ///< Target bone -> ours.
    std::vector<i32> targetOf_; ///< Our bone -> the target's.
    std::vector<Fate> fate_;
    /// Per target bone: the ids of ours whose motion moves it.
    std::vector<std::unordered_set<u32>> influencers_;
    std::unordered_set<u32> ourBoneIds_, targetBoneIds_;
    /// Per container of ours: id -> ref.
    std::vector<std::unordered_map<u32, u32>> refsOf_;
    std::unique_ptr<io::M3ModelAdapter> adapter_;

    /// Per target bone and channel: the interpolation it is written with, or
    /// -1 when nothing drives it.
    std::vector<std::array<i32, kChannels>> driven_;
    std::set<std::size_t> unbound_;
    std::unordered_set<u32> others_;
    std::unordered_set<u32> movedIds_;
    wm3::Model file_;
};

void Retargeter::Match() {
    std::unordered_map<std::string, u32> ourByKey;
    for (u32 e = 0; e < ours_.bones.size(); ++e)
        ourByKey.emplace(M3aBoneKey(ours_.bones[e].name), e);
    matchOf_.assign(target_.bones.size(), -1);
    targetOf_.assign(ours_.bones.size(), -1);
    for (std::size_t t = 0; t < target_.bones.size(); ++t) {
        const auto it = ourByKey.find(M3aBoneKey(target_.bones[t].name));
        if (it == ourByKey.end())
            continue;
        matchOf_[t] = static_cast<i32>(it->second);
        if (targetOf_[it->second] < 0)
            targetOf_[it->second] = static_cast<i32>(t);
    }
}

void Retargeter::Judge() {
    // The target's height, from where its bind stands the bones.
    Vector3f lo{0, 0, 0}, hi{0, 0, 0};
    for (std::size_t t = 0; t < target_.bones.size(); ++t) {
        const Vector3f at = RowOf(Matrix44f::inverse(InverseBindOf(target_, t)), 3);
        lo = {std::min(lo.x, at.x), std::min(lo.y, at.y), std::min(lo.z, at.z)};
        hi = {std::max(hi.x, at.x), std::max(hi.y, at.y), std::max(hi.z, at.z)};
    }
    const f32 height = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 1e-2f});
    length_ = tolerance_.length * height;

    // Ours as it is: the same bind, rest and parent, the bind the parent's too.
    constexpr f32 kSame = 1e-4f;
    const auto sameBind = [&](std::size_t t) {
        const i32 e = matchOf_[t];
        return e >= 0 && MatricesNear(InverseBindOf(target_, t), InverseBindOf(ours_, static_cast<std::size_t>(e)),
                                      kSame, kSame * height);
    };
    fate_.assign(target_.bones.size(), Fate::Rest);
    for (std::size_t t = 0; t < target_.bones.size(); ++t) {
        const i32 e = matchOf_[t];
        if (e < 0)
            continue;
        const wm3::Bone& mine = ours_.bones[static_cast<std::size_t>(e)];
        const wm3::Bone& theirs = target_.bones[t];
        const i32 pe = ParentOf(ours_, static_cast<std::size_t>(e));
        const i32 pt = ParentOf(target_, t);
        const bool sameParent = pe < 0 ? pt < 0 : targetOf_[static_cast<std::size_t>(pe)] == pt;
        const bool sameRest = VectorGap(mine.position.initValue, theirs.position.initValue) <= kSame * height &&
                              TurnGap(mine.rotation.initValue, theirs.rotation.initValue) <= kSame &&
                              VectorGap(mine.scale.initValue, theirs.scale.initValue) <= kSame;
        fate_[t] = sameParent && sameRest && sameBind(t) && (pt < 0 || sameBind(static_cast<std::size_t>(pt)))
                       ? Fate::Copied
                       : Fate::Rebuilt;
    }
}

void Retargeter::Influencers() {
    // A bone's world moves with its own tracks and its ancestors', and the
    // target's parent chain plays what ours matched to it do.
    influencers_.assign(target_.bones.size(), {});
    const auto chainOf = [&](i32 e, std::unordered_set<u32>& into) {
        for (std::size_t guard = 0; e >= 0 && guard < ours_.bones.size(); ++guard) {
            for (u32 c = kT; c <= kS; ++c)
                if (Bound(IdOf(ours_.bones[static_cast<std::size_t>(e)], c)))
                    into.insert(IdOf(ours_.bones[static_cast<std::size_t>(e)], c));
            e = ParentOf(ours_, static_cast<std::size_t>(e));
        }
    };
    for (std::size_t t = 0; t < target_.bones.size(); ++t) {
        if (fate_[t] != Fate::Rebuilt)
            continue;
        chainOf(matchOf_[t], influencers_[t]);
        for (i32 a = ParentOf(target_, t); a >= 0; a = ParentOf(target_, static_cast<std::size_t>(a)))
            chainOf(matchOf_[static_cast<std::size_t>(a)], influencers_[t]);
    }
}

std::vector<Matrix44f> Retargeter::Pose(io::M3ModelAdapter& adapter, std::size_t s, i32 time, bool loop) const {
    const i32 elapsed = time - static_cast<i32>(ours_.sequences[s].startFrame);
    ClipRef clip;
    clip.sequence = static_cast<i32>(s);
    clip.timeMs = elapsed;
    clip.elapsedMs = elapsed;
    clip.loop = loop;
    PoseRequest request;
    request.clips = std::span<const ClipRef>(&clip, 1);
    renderer::model::FrameState pose = adapter.Evaluate(request);
    pose.boneWorldMatrices.resize(ours_.bones.size(), Matrix44f::identity());
    return std::move(pose.boneWorldMatrices);
}

void Retargeter::CopyTrack(const Stc& from, u32 ref, Out& to, u32 id) {
    const u32 slot = ref >> 16, block = ref & 0xFFFFu;
    const auto copy = [&](auto member) {
        const auto& source = from.*member;
        if (block >= source.size())
            return false;
        auto& into = to.stc.*member;
        into.push_back(source[block]);
        to.pairs.emplace_back(id, (slot << 16) | static_cast<u32>(into.size() - 1));
        return true;
    };
    switch (slot) {
    case 0:
        if (copy(&Stc::sdev))
            // An event fires on a bone of ours: on the target's of that name.
            for (wm3::Event& event : to.stc.sdev.back().keys)
                if (event.boneIndex != kNoBone)
                    event.boneIndex = event.boneIndex < targetOf_.size() && targetOf_[event.boneIndex] >= 0
                                          ? static_cast<u16>(targetOf_[event.boneIndex])
                                          : kNoBone;
        break;
    case 1: copy(&Stc::sd2v); break;
    case 2: copy(&Stc::sd3v); break;
    case 3: copy(&Stc::sd4q); break;
    case 4: copy(&Stc::sdcc); break;
    case 5: copy(&Stc::sdr3); break;
    case 6: copy(&Stc::sdu8); break;
    case 7: copy(&Stc::sds6); break;
    case 8: copy(&Stc::sdu6); break;
    case 9: copy(&Stc::sds3); break;
    case 10: copy(&Stc::sdu3); break;
    case 11: copy(&Stc::sdfg); break;
    case 12: copy(&Stc::sdmb); break;
    default: break;
    }
}

void Retargeter::Drive(std::size_t t, u32 channel, u16 interp) {
    if (driven_[t][channel] < 0)
        driven_[t][channel] = interp;
}

void Retargeter::Sequence(std::size_t s) {
    const wm3::Sequence& sequence = ours_.sequences[s];
    const wm3::AnimationGroup& group = ours_.animationGroups[s];
    std::vector<u32> containers;
    for (const u32 c : group.subtrackIndices)
        if (c < ours_.subTrackCollections.size())
            containers.push_back(c);
    // Highest priority first, as the game spends a clip's weight.
    std::vector<std::size_t> byPriority(containers.size());
    for (std::size_t k = 0; k < byPriority.size(); ++k)
        byPriority[k] = k;
    std::stable_sort(byPriority.begin(), byPriority.end(), [&](std::size_t a, std::size_t b) {
        return ours_.subTrackCollections[containers[a]].animPriority >
               ours_.subTrackCollections[containers[b]].animPriority;
    });

    std::vector<Out> outs(containers.size());
    for (std::size_t k = 0; k < containers.size(); ++k) {
        const Stc& from = ours_.subTrackCollections[containers[k]];
        outs[k].stc = from;
        ClearTracks(outs[k].stc);
        for (const auto& [id, ref] : refsOf_[containers[k]])
            movedIds_.insert(id);
    }

    // When to sample: a 30 Hz grid, and every time the clip states a key.
    const i32 start = static_cast<i32>(sequence.startFrame);
    const i32 end = std::max(start, static_cast<i32>(sequence.endFrame));
    std::vector<i32> times;
    for (i32 k = 0;; ++k) {
        const i32 time = start + static_cast<i32>(std::lround(k * kGridMs));
        if (time >= end)
            break;
        times.push_back(time);
    }
    times.push_back(end);
    for (const u32 c : containers) {
        const Stc& stc = ours_.subTrackCollections[c];
        const auto stamps = [&](const auto& blocks) {
            for (const auto& block : blocks)
                for (const i32 time : block.timestamps)
                    if (time > start && time < end)
                        times.push_back(time);
        };
        stamps(stc.sd3v);
        stamps(stc.sd4q);
    }
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());

    const bool looping = !wm3::hasFlag(sequence.flags, wm3::SequenceFlag::NotLooping);
    std::vector<std::vector<Matrix44f>> worlds(times.size());
    for (std::size_t k = 0; k < times.size(); ++k)
        worlds[k] = Pose(*adapter_, s, times[k], looping && k + 1 < times.size());

    // Each target bone as the file will play it, parents first.
    const std::size_t bones = target_.bones.size();
    std::vector<std::vector<Matrix44f>> played(times.size(), std::vector<Matrix44f>(bones));
    const auto parentPlayed = [&](std::size_t k, std::size_t t) {
        const i32 pt = ParentOf(target_, t);
        return pt >= 0 ? played[k][static_cast<std::size_t>(pt)] : Matrix44f::identity();
    };
    const auto ourLocal = [&](std::size_t k, std::size_t e) {
        const i32 pe = ParentOf(ours_, e);
        return pe >= 0 ? worlds[k][e] * Matrix44f::inverse(worlds[k][static_cast<std::size_t>(pe)]) : worlds[k][e];
    };
    // Our tracks for one channel, each in the container it plays from.
    const auto copyChannel = [&](std::size_t t, std::size_t e, u32 channel) {
        const wm3::Bone& mine = ours_.bones[e];
        const u32 ourId = IdOf(mine, channel), theirId = IdOf(target_.bones[t], channel);
        if (!Bound(ourId))
            return true;
        bool any = false;
        for (std::size_t k = 0; k < containers.size(); ++k) {
            const auto it = refsOf_[containers[k]].find(ourId);
            if (it == refsOf_[containers[k]].end())
                continue;
            any = true;
            if (!Bound(theirId))
                break;
            CopyTrack(ours_.subTrackCollections[containers[k]], it->second, outs[k], theirId);
        }
        if (any && !Bound(theirId)) {
            Unbound(t, channel);
            return false;
        }
        if (any)
            Drive(t, channel, InterpOf(mine, channel));
        return true;
    };

    for (std::size_t t = 0; t < bones; ++t) {
        const wm3::Bone& theirs = target_.bones[t];
        const Trs rest{theirs.position.initValue, theirs.rotation.initValue, theirs.scale.initValue};
        const i32 match = matchOf_[t];
        switch (fate_[t]) {
        case Fate::Rest:
            for (std::size_t k = 0; k < times.size(); ++k)
                played[k][t] = ComposeLocal(rest.t, rest.q, rest.s) * parentPlayed(k, t);
            break;
        case Fate::Copied: {
            const std::size_t e = static_cast<std::size_t>(match);
            std::array<bool, 3> reached{};
            for (u32 c = kT; c <= kS; ++c)
                reached[c] = copyChannel(t, e, c);
            copyChannel(t, e, kV);
            const bool whole = reached[kT] && reached[kR] && reached[kS];
            for (std::size_t k = 0; k < times.size(); ++k) {
                Matrix44f local = ourLocal(k, e);
                if (!whole) {
                    // A channel the target names no id for plays its rest.
                    Trs at = Decompose(local, rest.q);
                    at.t = reached[kT] ? at.t : rest.t;
                    at.q = reached[kR] ? at.q : rest.q;
                    at.s = reached[kS] ? at.s : rest.s;
                    local = ComposeLocal(at.t, at.q, at.s);
                }
                played[k][t] = local * parentPlayed(k, t);
            }
            break;
        }
        case Fate::Rebuilt: {
            const std::size_t e = static_cast<std::size_t>(match);
            copyChannel(t, e, kV);
            // The container the solved tracks go in: the first, highest
            // priority first, that moves this bone or fills what it does not.
            i32 into = -1;
            for (const std::size_t k : byPriority) {
                const Stc& stc = ours_.subTrackCollections[containers[k]];
                bool moves = stc.runsConcurrent == 0;
                for (auto it = influencers_[t].begin(); !moves && it != influencers_[t].end(); ++it)
                    moves = refsOf_[containers[k]].count(*it) != 0;
                if (moves) {
                    into = static_cast<i32>(k);
                    break;
                }
            }

            // Its skin as ours: world = bind * our inverse bind * our world.
            const Matrix44f skin = Matrix44f::inverse(InverseBindOf(target_, t)) * InverseBindOf(ours_, e);
            std::vector<Trs> wanted(times.size());
            for (std::size_t k = 0; k < times.size(); ++k) {
                const Matrix44f local = skin * worlds[k][e] * Matrix44f::inverse(parentPlayed(k, t));
                wanted[k] = Decompose(local, k > 0 ? wanted[k - 1].q : rest.q);
                // One hemisphere: the raw lerp would turn the long way round.
                if (k > 0 && wanted[k].q.dot(wanted[k - 1].q) < 0.0f)
                    wanted[k].q = -wanted[k].q;
            }

            std::vector<Trs> plays(times.size(), rest);
            const auto block = [&](auto keys) {
                using T = typename decltype(keys)::value_type;
                wm3::AnimBlock<T> made;
                made.flags = 0;
                made.endFrame = sequence.endFrame;
                made.keys = std::move(keys);
                return made;
            };
            const auto write = [&](u32 channel, u32 slot, auto& blocks, auto made) {
                const u32 id = IdOf(theirs, channel);
                if (!Bound(id)) {
                    Unbound(t, channel);
                    return false;
                }
                blocks.push_back(std::move(made));
                outs[static_cast<std::size_t>(into)].pairs.emplace_back(id, (slot << 16) |
                                                                                static_cast<u32>(blocks.size() - 1));
                Drive(t, channel, 1);
                return true;
            };
            if (into >= 0) {
                Stc& stc = outs[static_cast<std::size_t>(into)].stc;
                const std::span<const i32> span(times);

                // Translation.
                bool moved = false;
                for (const Trs& at : wanted)
                    moved = moved || VectorGap(at.t, rest.t) > length_;
                if (moved) {
                    const std::vector<std::size_t> kept = Thin(
                        span,
                        [&](std::size_t i, std::size_t j, std::size_t k, f32 f) {
                            return VectorGap(Mix(wanted[i].t, wanted[j].t, f), wanted[k].t) <= length_;
                        },
                        [](std::size_t, std::size_t) { return true; });
                    wm3::AnimBlock<Vector3f> made = block(std::vector<Vector3f>{});
                    for (const std::size_t k : kept) {
                        made.timestamps.push_back(times[k]);
                        made.keys.push_back(wanted[k].t);
                    }
                    if (write(kT, 2, stc.sd3v, made))
                        for (std::size_t k = 0; k < times.size(); ++k)
                            plays[k].t = Play(made, times[k], Mix);
                }

                // Rotation, within its span and its sag.
                moved = false;
                for (const Trs& at : wanted)
                    moved = moved || TurnGap(at.q, rest.q) > tolerance_.turn;
                if (moved) {
                    const f32 widest = std::cos(wem::kM3MaxSpanDegrees * 0.5f * std::numbers::pi_v<f32> / 180.0f);
                    const std::vector<std::size_t> kept = Thin(
                        span,
                        [&](std::size_t i, std::size_t j, std::size_t k, f32 f) {
                            return TurnGap(wem::M3LerpQuatRaw(wanted[i].q, wanted[j].q, f), wanted[k].q) <=
                                   tolerance_.turn;
                        },
                        [&](std::size_t i, std::size_t j) { return std::fabs(wanted[i].q.dot(wanted[j].q)) >= widest; });
                    std::vector<i32> stamps;
                    std::vector<Quaternion> keys;
                    for (const std::size_t k : kept) {
                        stamps.push_back(times[k]);
                        keys.push_back(wanted[k].q);
                    }
                    // A turn past the widest span between two samples is cut on its arc.
                    wem::M3SubdivideRotations(stamps, keys);
                    wm3::AnimBlock<Quaternion> made = block(std::move(keys));
                    made.timestamps = std::move(stamps);
                    if (write(kR, 3, stc.sd4q, made))
                        for (std::size_t k = 0; k < times.size(); ++k)
                            plays[k].q = Play(made, times[k], wem::M3LerpQuatRaw);
                }

                // Scale.
                moved = false;
                for (const Trs& at : wanted)
                    moved = moved || VectorGap(at.s, rest.s) > tolerance_.scale;
                if (moved) {
                    const std::vector<std::size_t> kept = Thin(
                        span,
                        [&](std::size_t i, std::size_t j, std::size_t k, f32 f) {
                            return VectorGap(Mix(wanted[i].s, wanted[j].s, f), wanted[k].s) <= tolerance_.scale;
                        },
                        [](std::size_t, std::size_t) { return true; });
                    wm3::AnimBlock<Vector3f> made = block(std::vector<Vector3f>{});
                    for (const std::size_t k : kept) {
                        made.timestamps.push_back(times[k]);
                        made.keys.push_back(wanted[k].s);
                    }
                    if (write(kS, 2, stc.sd3v, made))
                        for (std::size_t k = 0; k < times.size(); ++k)
                            plays[k].s = Play(made, times[k], Mix);
                }
            }
            for (std::size_t k = 0; k < times.size(); ++k)
                played[k][t] = ComposeLocal(plays[k].t, plays[k].q, plays[k].s) * parentPlayed(k, t);
            break;
        }
        }
    }

    // What else the clip moves — materials, lights, emitters, its events and
    // bounds — under its own ids.
    for (std::size_t k = 0; k < containers.size(); ++k) {
        const Stc& from = ours_.subTrackCollections[containers[k]];
        const std::size_t count = std::min(from.animIds.size(), from.animRefs.size());
        for (std::size_t n = 0; n < count; ++n) {
            const u32 id = from.animIds[n];
            if (ourBoneIds_.count(id) != 0 || targetBoneIds_.count(id) != 0)
                continue;
            CopyTrack(from, from.animRefs[n], outs[k], id);
            if ((from.animRefs[n] >> 16) != kSlotEvent)
                others_.insert(id);
        }
    }

    wm3::AnimationGroup written = group;
    written.subtrackIndices.clear();
    for (Out& out : outs) {
        // Sorted by id, the engine binary-searches them; one block an id.
        std::stable_sort(out.pairs.begin(), out.pairs.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [id, ref] : out.pairs) {
            if (!out.stc.animIds.empty() && out.stc.animIds.back() == id)
                continue;
            out.stc.animIds.push_back(id);
            out.stc.animRefs.push_back(ref);
        }
        written.subtrackIndices.push_back(static_cast<u32>(file_.subTrackCollections.size()));
        file_.subTrackCollections.push_back(std::move(out.stc));
    }
    file_.animationGroups.push_back(std::move(written));
    file_.sequences.push_back(sequence);
}

void Retargeter::SolveFlags(wm3::Model& file) const {
    // `m3_anim::SolveBoneAnimFlags`, which the editor runs on load only while
    // the file does not say it has.
    const auto bound = [](u16 flags) { return (flags & 0x2u) != 0; };
    for (std::size_t i = 0; i < file.bones.size(); ++i) {
        wm3::Bone& bone = file.bones[i];
        u32 flags = static_cast<u32>(bone.flags);
        if (bound(bone.position.flags) || bound(bone.rotation.flags) || bound(bone.scale.flags))
            flags |= 0x2200u;
        if (bound(bone.visibility.flags))
            flags |= 0xC000u;
        for (i32 p = ParentOf(file, i); p >= 0; p = ParentOf(file, static_cast<std::size_t>(p))) {
            const u32 above = static_cast<u32>(file.bones[static_cast<std::size_t>(p)].flags);
            if ((above & 0x2200u) != 0)
                flags |= 0x2000u;
            if ((above & 0xC000u) != 0)
                flags |= 0x8000u;
        }
        bone.flags = static_cast<wm3::BoneFlag>(flags);
    }
}

M3aRetarget Retargeter::Run() {
    M3aRetarget result;
    if (target_.bones.empty()) {
        result.error = "the target model has no bones";
        return result;
    }
    if (ours_.bones.empty()) {
        result.error = "the model has no bones to animate";
        return result;
    }
    Match();
    Judge();
    Influencers();

    for (const wm3::Bone& bone : ours_.bones)
        for (u32 c = kT; c < kChannels; ++c)
            if (Bound(IdOf(bone, c)))
                ourBoneIds_.insert(IdOf(bone, c));
    for (const wm3::Bone& bone : target_.bones)
        for (u32 c = kT; c < kChannels; ++c)
            if (Bound(IdOf(bone, c)))
                targetBoneIds_.insert(IdOf(bone, c));
    refsOf_.resize(ours_.subTrackCollections.size());
    for (std::size_t c = 0; c < ours_.subTrackCollections.size(); ++c) {
        const Stc& stc = ours_.subTrackCollections[c];
        for (std::size_t n = 0; n < std::min(stc.animIds.size(), stc.animRefs.size()); ++n)
            refsOf_[c].emplace(stc.animIds[n], stc.animRefs[n]);
    }

    // Ours played as the game plays it: its skeleton and clips alone.
    wm3::Model played;
    played.forceVersion(ours_.getVersion());
    played.flags = ours_.flags;
    played.bones = ours_.bones;
    played.initialReference = ours_.initialReference;
    played.sequences = ours_.sequences;
    played.subTrackCollections = ours_.subTrackCollections;
    played.animationGroups = ours_.animationGroups;
    played.animationStates = ours_.animationStates;
    adapter_ = std::make_unique<io::M3ModelAdapter>(std::move(played));

    file_.forceVersion(ours_.getVersion());
    file_.name = ours_.name;
    driven_.assign(target_.bones.size(), {-1, -1, -1, -1});
    for (std::size_t s = 0; s < ours_.sequences.size() && s < ours_.animationGroups.size(); ++s) {
        if (!globalLoops_ && wm3::hasFlag(ours_.sequences[s].flags, wm3::SequenceFlag::AlwaysGlobal))
            continue;
        Sequence(s);
    }
    if (file_.sequences.empty()) {
        result.error = "no animation to export";
        return result;
    }

    // One state per distinct id list, in the order the sequences play them.
    for (Stc& stc : file_.subTrackCollections) {
        u32 state = 0;
        while (state < file_.animationStates.size() && file_.animationStates[state].animIds != stc.animIds)
            ++state;
        if (state == file_.animationStates.size()) {
            wm3::AnimationState made;
            made.animIds = stc.animIds;
            made.unknown = kStateLinks;
            file_.animationStates.push_back(std::move(made));
        }
        stc.animationStateIndex = static_cast<u16>(state);
        stc.animationStateIndexCopy = stc.animationStateIndex;
    }

    // The target's skeleton, its ids and rests, saying which channels this
    // file drives. A file's refs pass their interpolation to the model's of the
    // same id, so none here steps one the target's own clips move.
    file_.bones = target_.bones;
    for (std::size_t t = 0; t < file_.bones.size(); ++t)
        for (u32 c = kT; c < kChannels; ++c)
            WithRef(file_.bones[t], c, [&](auto& ref) {
                if (driven_[t][c] >= 0) {
                    ref.flags = static_cast<u16>(ref.flags | kBound);
                    ref.interpType = static_cast<u16>(driven_[t][c]);
                } else if (Bound(ref.animId) && ref.interpType == 0) {
                    ref.interpType = 1;
                }
            });
    SolveFlags(file_);
    file_.initialReference = target_.initialReference;
    file_.bounds = target_.bounds;
    wm3::MeshDivision division;
    if (!ours_.divisions.empty()) {
        division = ours_.divisions.front();
        division.faces.clear();
        division.regions.clear();
        division.batches.clear();
        division.msec.clear();
    }
    file_.divisions.push_back(std::move(division));

    M3aBoneReport& bones = result.bones;
    bones.targetBones = static_cast<u32>(target_.bones.size());
    for (const Fate fate : fate_)
        ++(fate == Fate::Copied ? bones.copied : fate == Fate::Rebuilt ? bones.rebuilt : bones.rest);
    for (std::size_t e = 0; e < ours_.bones.size(); ++e) {
        if (targetOf_[e] >= 0)
            continue;
        bool moves = false;
        for (u32 c = kT; c < kChannels && !moves; ++c)
            moves = movedIds_.count(IdOf(ours_.bones[e], c)) != 0;
        if (moves)
            bones.dropped.push_back(NameOf(ours_.bones[e]));
    }
    bones.unbound = static_cast<u32>(unbound_.size());
    bones.otherTracks = static_cast<u32>(others_.size());

    result.sequences = static_cast<u32>(file_.sequences.size());
    for (const Stc& stc : file_.subTrackCollections) {
        const auto count = [&](const auto& blocks) {
            for (const auto& block : blocks)
                result.keys += static_cast<u32>(block.timestamps.size());
        };
        count(stc.sd3v);
        count(stc.sd4q);
        count(stc.sdfg);
    }
    result.file = std::move(file_);
    return result;
}

} // namespace

M3aKeyTolerance M3aKeyTolerance::Within(std::optional<f32> percent) {
    M3aKeyTolerance tolerance;
    if (percent && *percent > 0.0f) {
        const f32 share = *percent / 100.0f;
        tolerance.length = std::max(tolerance.length, share);
        tolerance.turn = std::max(tolerance.turn, 2.0f * share);
        tolerance.scale = std::max(tolerance.scale, share);
    }
    return tolerance;
}

std::string M3aBoneKey(std::string_view name) {
    while (!name.empty() && name.back() == '\0')
        name.remove_suffix(1);
    std::string key(name);
    for (char& c : key)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return key;
}

M3aRetarget RetargetToM3a(const wm3::Model& ours, const wm3::Model& target, bool globalLoops,
                          const M3aKeyTolerance& tolerance) {
    return Retargeter(ours, target, globalLoops, tolerance).Run();
}

std::shared_ptr<const wm3::Model> ReadM3aTarget(std::span<const u8> bytes, std::string& error) {
    wm3::Parser parser;
    auto model = std::make_shared<wm3::Model>(parser.parse(bytes));
    if (parser.lastParseFailed()) {
        error = "not a StarCraft II model";
        return nullptr;
    }
    if (model->bones.empty()) {
        error = "the model has no bones";
        return nullptr;
    }
    error.clear();
    return model;
}

M3aExportReport ExportModelAsM3a(const M3aExportRequest& request) {
    M3aExportReport report;
    report.formatId = "m3";
    if (!request.target) {
        report.error = "no model to animate";
        return report;
    }
    report.profile = request.profile.value_or(
        wem::M3Converter::ProfileForVersion(static_cast<u32>(std::max(request.target->getVersion(), 0))));

    // Ours as an `.m3`, in memory: every stage, constraint and bake keyed.
    // Nothing of it but the skeleton and the clips reaches the file.
    wm3::Model ours;
    M3ExportRequest m3;
    m3.subject = request.subject;
    m3.options.profile = report.profile;
    m3.options.textures = false;
    m3.options.effects = false;
    m3.options.childModels = ChildModels::Off;
    m3.options.eventObjects = EventObjects::Off;
    m3.options.standardRefs = false;
    m3.options.reduceKeysPercent = request.options.reduceKeysPercent;
    m3.options.bakedKeys = true;
    m3.options.clips = request.options.clips;
    m3.checkOnly = true;
    m3.modelOut = &ours;
    M3ExportReport made = ExportModelAsM3(m3);
    report.diagnostics = std::move(made.diagnostics);
    report.keys = std::move(made.keys);
    report.scale = made.scale;
    if (!made.ok) {
        report.error = made.error.empty() ? "the model could not be converted" : made.error;
        return report;
    }

    M3aRetarget retarget = RetargetToM3a(ours, *request.target, request.options.globalLoops,
                                         M3aKeyTolerance::Within(request.options.reduceKeysPercent));
    report.bones = std::move(retarget.bones);
    report.sequences = retarget.sequences;
    report.trackKeys = retarget.keys;
    if (!retarget.file) {
        report.error = retarget.error;
        return report;
    }
    retarget.file->name = io::PathToUtf8(request.subject.outPath.stem());
    report.error = WriteModelFile(request.subject.outPath, [&](const std::string& path) {
        wm3::Writer writer;
        writer.write(path, *retarget.file);
    });
    report.ok = report.error.empty();
    return report;
}

} // namespace whiteout::flakes

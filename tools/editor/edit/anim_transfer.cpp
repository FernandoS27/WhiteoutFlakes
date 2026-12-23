#include "edit/anim_transfer.h"

#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/node_poser.h"
#include "io/mdx_eval_math.h"

#include <whiteout/models/wem/anim/key_reduce.h>

#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/rigging/record.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <tuple>
#include <type_traits>
#include <unordered_map>

namespace whiteout::flakes::edit {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

// ---- Names ---------------------------------------------------------------------------

std::vector<std::string> Words(const std::string& name) {
    std::vector<std::string> words;
    std::string word;
    const auto flush = [&] {
        if (!word.empty())
            words.push_back(word);
        word.clear();
    };
    for (usize i = 0; i < name.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        if (!std::isalnum(c)) {
            flush();
            continue;
        }
        if (!word.empty()) {
            const unsigned char prev = static_cast<unsigned char>(name[i - 1]);
            const bool caseEdge = std::islower(prev) && std::isupper(c);
            const bool digitEdge = std::isdigit(prev) != 0 && std::isdigit(c) == 0 ||
                                   std::isdigit(prev) == 0 && std::isdigit(c) != 0;
            if (caseEdge || digitEdge)
                flush();
        }
        word.push_back(static_cast<char>(std::tolower(c)));
    }
    flush();
    return words;
}

bool AllDigits(const std::string& word) {
    return !word.empty() && std::all_of(word.begin(), word.end(),
                                        [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
}

// ---- Transforms ----------------------------------------------------------------------

wem::Transform Turn(const Quaternion& q) {
    wem::Transform out;
    out.rotation = q;
    return out;
}

/// The frame's turn, scale and shear set aside.
Quaternion TurnOf(const Matrix44f& frame) {
    return wem::FromMatrix(frame).rotation.normalized();
}

Vector3f OriginOf(const Matrix44f& frame) {
    return Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]};
}

/// Row-convention product, @p first applied first: `first · then`.
Quaternion Then(const Quaternion& first, const Quaternion& then) {
    return wem::Compose(Turn(then), Turn(first)).rotation.normalized();
}

Quaternion Undone(const Quaternion& q) {
    return wem::Inverse(Turn(q)).rotation.normalized();
}

Vector3f Rotated(const Quaternion& q, const Vector3f& v) {
    return wem::TransformPoint(Turn(q), v);
}

/// The shortest turn taking direction @p from onto @p to, in the same
/// convention `Rotated` applies.
Quaternion Arc(Vector3f from, Vector3f to) {
    const f32 a = from.length();
    const f32 b = to.length();
    if (a < 1e-6f || b < 1e-6f)
        return Quaternion::identity();
    from = from * (1.0f / a);
    to = to * (1.0f / b);
    const f32 d = std::clamp(from.dot(to), -1.0f, 1.0f);
    Vector3f axis = cross(from, to);
    f32 angle = std::acos(d);
    if (axis.length() < 1e-6f) {
        if (d > 0.0f)
            return Quaternion::identity();
        // Opposite: any axis across the bone.
        axis = std::abs(from.x) < 0.9f ? cross(from, Vector3f{1, 0, 0}) : cross(from, Vector3f{0, 1, 0});
        angle = kPi;
    }
    Quaternion q = Quaternion::from_axis_angle(axis.normalized(), angle);
    // The constructor's sense is not the one `Rotated` applies everywhere, so
    // it is checked rather than assumed.
    if ((Rotated(q, from) - to).length() > 1e-3f)
        q = Quaternion::from_axis_angle(axis.normalized(), -angle);
    return q;
}

template <class T>
std::vector<u8> Bytes(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

template <class T>
T Load(std::span<const u8> bytes) {
    T value{};
    if (bytes.size() >= sizeof(T))
        std::memcpy(&value, bytes.data(), sizeof(T));
    return value;
}

// ---- The rigs ------------------------------------------------------------------------

std::vector<u32> Depths(const wem::NodeTree& tree) {
    const u32 count = tree.size();
    std::vector<u32> depth(count, ~0u);
    for (u32 n = 0; n < count; ++n) {
        u32 d = 0;
        u32 at = n;
        // A cycle, which no renderer composes, is cut at the node count.
        while (tree.nodes[at].parent < count && tree.nodes[at].parent != at && d < count) {
            at = tree.nodes[at].parent;
            ++d;
        }
        depth[n] = d;
    }
    return depth;
}

std::vector<std::vector<u32>> ChildrenOf(const wem::NodeTree& tree) {
    std::vector<std::vector<u32>> children(tree.size());
    for (u32 n = 0; n < tree.size(); ++n) {
        const u32 parent = tree.nodes[n].parent;
        if (parent < tree.size() && parent != n)
            children[parent].push_back(n);
    }
    return children;
}

bool IsBelow(const wem::NodeTree& tree, u32 node, u32 ancestor) {
    u32 at = node;
    for (u32 guard = 0; guard < tree.size(); ++guard) {
        const u32 parent = tree.nodes[at].parent;
        if (parent >= tree.size() || parent == at)
            return false;
        if (parent == ancestor)
            return true;
        at = parent;
    }
    return false;
}

/// Which way a figure faces, from where its left and right halves stand at
/// rest: +Y is the figure's left, so forward is left × up. Zero when the rig
/// record names no sides.
Vector3f FacingOf(const wem::Model& model, std::span<const Matrix44f> rest) {
    Vector3f left{0, 0, 0};
    Vector3f right{0, 0, 0};
    u32 lefts = 0;
    u32 rights = 0;
    for (u32 n = 0; n < model.nodes.size() && n < rest.size(); ++n) {
        const wem::Node& node = model.nodes.nodes[n];
        if (!TransfersNode(node))
            continue;
        if (node.rig.side == wem::RigSide::Left) {
            left = left + OriginOf(rest[n]);
            ++lefts;
        } else if (node.rig.side == wem::RigSide::Right) {
            right = right + OriginOf(rest[n]);
            ++rights;
        }
    }
    if (lefts == 0 || rights == 0)
        return Vector3f{0, 0, 0};
    const Vector3f across = left * (1.0f / static_cast<f32>(lefts)) - right * (1.0f / static_cast<f32>(rights));
    Vector3f forward = cross(across, Vector3f{0, 0, 1});
    forward.z = 0.0f;
    return forward.length() < 1e-5f ? Vector3f{0, 0, 0} : forward.normalized();
}

/// The extent along +Z of @p joints at rest: the matched ones, so that a
/// portrait's backdrop bone far overhead is not the figure's height.
f32 HeightOf(std::span<const Matrix44f> rest, std::span<const u32> joints) {
    f32 lo = 0.0f;
    f32 hi = 0.0f;
    bool any = false;
    for (const u32 n : joints) {
        if (n >= rest.size())
            continue;
        const f32 z = OriginOf(rest[n]).z;
        lo = any ? std::min(lo, z) : z;
        hi = any ? std::max(hi, z) : z;
        any = true;
    }
    return any ? hi - lo : 0.0f;
}

/// @p node's frame composed from its parent's and its own track values,
/// exactly as `PoseNodes` composes it, with @p t for its translation.
Matrix44f ComposedWith(const wem::NodeTree& tree, const NodePose& pose, u32 node, const Vector3f& t) {
    return ComposeNodeOf(tree, pose, node, t, pose.r[node], pose.s[node]).frame;
}

/// @p node's frame composed again. A Warcraft III camera keeps the frame it
/// was posed at: it hangs from nothing.
void Recompose(const wem::NodeTree& tree, NodePose& pose, u32 node) {
    if (tree.rig != wem::RigConvention::PivotRelative || tree.nodes[node].kind != wem::NodeKind::Camera)
        pose.frame[node] = ComposedWith(tree, pose, node, pose.t[node]);
}

/// How far @p node's own translation carries it in the world from where
/// @p from would stand it: what an eyelid's blink or a hip's sway is, apart
/// from every turn above it.
Vector3f Carried(const wem::NodeTree& tree, const NodePose& pose, u32 node, const Vector3f& from) {
    return OriginOf(ComposedWith(tree, pose, node, pose.t[node])) - OriginOf(ComposedWith(tree, pose, node, from));
}

/// How unlike two figures are posed, in radians: the angle between each driven
/// bone's line from its nearest driven ancestor in ours and in the donor's
/// faced our way, averaged by the bone's length. Zero for one skeleton in one
/// pose, whatever its size.
f32 Unlikeness(const wem::NodeTree& ours, const wem::NodeTree& theirs, std::span<const u32> source,
               std::span<const u32> driven, std::span<const Matrix44f> ourFrames,
               std::span<const Matrix44f> theirFrames, const Quaternion& facing) {
    std::vector<u8> isDriven(ours.size(), 0);
    for (const u32 t : driven)
        isDriven[t] = 1;
    f32 sum = 0.0f;
    f32 weight = 0.0f;
    for (const u32 t : driven) {
        u32 above = ours.nodes[t].parent;
        for (u32 guard = 0; above < ours.size() && !isDriven[above] && guard < ours.size(); ++guard) {
            const u32 next = ours.nodes[above].parent;
            above = next == above ? wem::kInvalidNode : next;
        }
        if (above >= ours.size() || above == t || !isDriven[above] || !IsBelow(theirs, source[t], source[above]))
            continue;
        const Vector3f mine = OriginOf(ourFrames[t]) - OriginOf(ourFrames[above]);
        const Vector3f other =
            Rotated(facing, OriginOf(theirFrames[source[t]]) - OriginOf(theirFrames[source[above]]));
        const f32 length = mine.length();
        if (length < 1e-4f || other.length() < 1e-4f)
            continue;
        sum += length * std::acos(std::clamp(mine.dot(other) / (length * other.length()), -1.0f, 1.0f));
        weight += length;
    }
    return weight > 0.0f ? sum / weight : 0.0f;
}

/// A `Ref_Head` or a `Head Ref`: an attachment point named for where it sits,
/// which the rig record reads as the bone it names. Matched by name only.
bool IsReference(const std::string& name) {
    const std::vector<std::string> words = Words(name);
    return std::find(words.begin(), words.end(), "ref") != words.end();
}

/// Whether two names share a word that is more than a side or a number: what
/// lets a chain pair `Tail2` with `tail_02` and not a calf with a hit volume.
bool ShareWord(const std::string& a, const std::string& b) {
    const std::vector<std::string> ours = Words(a);
    for (const std::string& word : Words(b)) {
        if (word.size() < 2 || AllDigits(word) || word == "bone" || word == "bip")
            continue;
        if (std::find(ours.begin(), ours.end(), word) != ours.end())
            return true;
    }
    return false;
}

// ---- Keys ----------------------------------------------------------------------------

bool Smooth(wem::Interpolation interp) {
    return interp == wem::Interpolation::Hermite || interp == wem::Interpolation::Bezier;
}

/// A sub-track of @p channelId elsewhere in the model, whose controller a new
/// one takes (a controller belongs to the channel); null when it has none.
const wem::SubTrack* KeyedTrack(const wem::Document& document, u32 model, u32 channelId) {
    for (const wem::Clip& clip : document.clips)
        if (clip.model == model)
            if (const wem::SubTrack* track = FindSubTrack(clip, channelId))
                return track;
    return nullptr;
}

/// @p values at @p times written into @p track. A smooth controller's
/// tangents follow the neighbours, as a key set in the curve editor gets them:
/// a Hermite tangent is a derivative, so the value in its slot would throw
/// every span far past its ends.
template <class T>
void EncodeBaked(wem::SubTrack& track, std::span<const f32> times, std::span<const T> values) {
    std::vector<CurveKey<T>> keys(values.size());
    for (usize k = 0; k < keys.size(); ++k) {
        keys[k].time = times[k];
        keys[k].value = keys[k].in = keys[k].out = values[k];
    }
    if (Smooth(track.interp))
        for (usize k = 0; k < keys.size(); ++k) {
            if constexpr (std::is_same_v<T, Quaternion>)
                DeriveSquadPoints(keys, k);
            else
                SmoothTangents(track.interp, keys, k);
        }
    EncodeKeys(track, keys);
}

struct Baked {
    u32 node = 0;
    u8 kind = 0;
    /// One element per sample, in the channel's value layout.
    std::vector<std::vector<u8>> values;
};

/// @p baked written as @p clip's sub-track for its channel, made when the
/// model has none, every sample a key: the transfer reduces them afterwards.
/// Returns the keys written, and adds the channel to @p written.
u32 WriteBaked(wem::Document& document, u32 model, u32 clip, std::span<const u32> ms, const Baked& baked,
               std::vector<u32>& written) {
    if (!CanKey(document, model, clip, baked.node, baked.kind).ok() || ms.empty())
        return 0;
    wem::Model& owner = document.models[model];
    const bool rotation = baked.kind == kTrsRotation;
    const wem::AnimChannel* existing = TrsChannel(owner, baked.node, baked.kind);
    if (!existing) {
        wem::AnimChannel made;
        made.id = owner.animChannels.nextFreeId();
        made.target = TrsTarget(baked.node, baked.kind);
        made.valueType = rotation ? wem::geom::AttrType::Quat : wem::geom::AttrType::F32x3;
        owner.animChannels.add(made);
        existing = TrsChannel(owner, baked.node, baked.kind);
    }
    const wem::AnimChannel channel = *existing;
    const bool uniform = channel.valueType == wem::geom::AttrType::F32;
    const bool wasKeyed = KeyedAnywhere(document, model, channel.id);
    const wem::SubTrack* keyed = KeyedTrack(document, model, channel.id);
    const wem::Interpolation interp =
        keyed ? keyed->interp : rotation ? wem::Interpolation::Slerp : wem::Interpolation::Linear;

    std::vector<u32> kept;
    for (u32 i = 0; i < ms.size(); ++i)
        kept.push_back(i);
    written.push_back(channel.id);

    wem::SubTrack track;
    track.channel = channel.id;
    track.interp = interp;
    // A TCB channel stays one: at (0, 0, 0) it is the same smooth curve.
    if (keyed && !keyed->tcb.empty())
        track.tcb.assign(3 * kept.size(), 0.0f);
    std::vector<f32> times;
    for (const u32 i : kept)
        times.push_back(static_cast<f32>(ms[i]) / 1000.0f);
    const auto encode = [&]<class T>(std::type_identity<T>) {
        std::vector<T> values;
        for (const u32 i : kept)
            values.push_back(Load<T>(baked.values[i]));
        EncodeBaked<T>(track, times, values);
    };
    if (rotation)
        encode(std::type_identity<Quaternion>{});
    else if (uniform)
        encode(std::type_identity<f32>{});
    else
        encode(std::type_identity<Vector3f>{});
    // Replaced where the channel plays, so a layered clip does not key it twice.
    wem::Clip& target = document.clips[clip];
    if (target.containers.empty())
        target.containers.emplace_back();
    const auto holds = [&](const wem::SubTrack& t) { return t.channel == channel.id; };
    wem::SubTrackContainer* home = &target.containers.front();
    for (wem::SubTrackContainer& container : target.containers)
        if (std::any_of(container.subTracks.begin(), container.subTracks.end(), holds)) {
            home = &container;
            break;
        }
    for (wem::SubTrackContainer& container : target.containers)
        std::erase_if(container.subTracks, holds);
    home->subTracks.push_back(std::move(track));
    HoldOtherAnimations(document, model, clip, channel.id, wasKeyed);
    return static_cast<u32>(kept.size());
}

std::string Lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

/// An animation's name as the game matches it: any case, and the spaces an
/// exporter left around it dropped (`Stand ` is the Stand).
std::string ClipKey(const std::string& name) {
    const usize first = name.find_first_not_of(' ');
    if (first == std::string::npos)
        return {};
    return Lower(name.substr(first, name.find_last_not_of(' ') - first + 1));
}

/// The model's Stand: one named just that, or failing it the first whose name
/// starts with it (`Stand - 1`, `stand_a`).
u32 StandOf(const wem::Document& document, u32 model) {
    u32 first = wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model || IsGlobalLoop(clip))
            continue;
        const std::string name = ClipKey(clip.name);
        if (name == "stand")
            return c;
        if (name.rfind("stand", 0) == 0 && first == wem::kInvalidIndex)
            first = c;
    }
    return first;
}

/// Our Stand, or failing one our first animation.
u32 OurStand(const wem::Document& document, u32 model) {
    if (const u32 stand = StandOf(document, model); stand != wem::kInvalidIndex)
        return stand;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model && !IsGlobalLoop(document.clips[c]))
            return c;
    return wem::kInvalidIndex;
}

/// Every channel of ours the bake left unkeyed in @p clip, as @p reference
/// plays it: the geoset alpha that hides a classic model's gore, a light, the
/// unmatched bones. Unkeyed, a channel keyed elsewhere shows its rest, which
/// is none of those. A same-named @p reference is copied stretched to the new
/// length, so a Death keeps its timing; any other is held at its first frame.
void CarryOwnChannels(wem::Document& document, u32 model, u32 clip, const wem::Clip& reference, bool sameNamed,
                      bool visibility) {
    const f32 stretch = reference.duration > 0.0f ? document.clips[clip].duration / reference.duration : 1.0f;
    const std::vector<wem::AnimChannel> channels = document.models[model].animChannels.channels;
    for (const wem::AnimChannel& channel : channels) {
        if (FindSubTrack(document.clips[clip], channel.id) || !KeyedAnywhere(document, model, channel.id))
            continue;
        const wem::Channel kind = channel.target.channel;
        if (!visibility && (kind == wem::Channel::Visibility || kind == wem::Channel::Alpha || kind == wem::Channel::Color))
            continue;
        const wem::SubTrack* keyed = FindSubTrack(reference, channel.id);
        if (!keyed)
            continue;
        wem::SubTrack track;
        if (sameNamed) {
            track = *keyed;
            // A Hermite tangent runs on its span's own parameter, so it survives.
            for (f32& time : track.times)
                time *= stretch;
        } else {
            track.channel = channel.id;
            track.interp = keyed->interp;
            track.times = {0.0f};
            if (!keyed->tcb.empty())
                track.tcb.assign(3, 0.0f);
            const std::vector<u8> value = SampleSubTrack(reference, *keyed, channel.valueType, ClipWindow(reference, 0, -1),
                                                         RestValue(document, model, channel));
            // One key, held: a Hermite vector's tangents are slopes, and flat.
            const bool slopes = keyed->interp == wem::Interpolation::Hermite &&
                                channel.valueType != wem::geom::AttrType::Quat;
            for (u32 slot = 0; slot < wem::ValuesPerKey(keyed->interp); ++slot) {
                if (slot > 0 && slopes)
                    track.values.insert(track.values.end(), value.size(), 0);
                else
                    track.values.insert(track.values.end(), value.begin(), value.end());
            }
        }
        wem::Clip& target = document.clips[clip];
        if (target.containers.empty())
            target.containers.emplace_back();
        target.containers.front().subTracks.push_back(std::move(track));
    }
}

/// Our animation @p name would replace: the same name as the game reads it.
u32 SameNamed(const wem::Document& document, u32 model, const std::string& name) {
    const std::string wanted = ClipKey(name);
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model == model && !IsGlobalLoop(clip) && ClipKey(clip.name) == wanted)
            return c;
    }
    return wem::kInvalidIndex;
}

} // namespace

u32 AlreadyNamed(const wem::Document& target, u32 model, const wem::Document& source, std::span<const u32> clips) {
    u32 count = 0;
    for (const u32 c : clips)
        if (c < source.clips.size() && SameNamed(target, model, source.clips[c].name) != wem::kInvalidIndex)
            ++count;
    return count;
}

// ---- The equivalence -----------------------------------------------------------------

u32 NodeEquivalence::matched() const {
    return static_cast<u32>(std::count_if(source.begin(), source.end(),
                                          [](u32 s) { return s != wem::kInvalidNode; }));
}

bool TransfersNode(const wem::Node& node) {
    return !node.removed && (node.kind == wem::NodeKind::Bone || node.kind == wem::NodeKind::Helper);
}

std::string NameKey(const std::string& name) {
    const std::vector<std::string> words = Words(name);
    std::vector<std::string> kept;
    for (usize i = 0; i < words.size(); ++i) {
        const std::string& word = words[i];
        // `Bip01`, `Bip001`: the biped's own prefix, and its number with it.
        if (word == "bip") {
            if (i + 1 < words.size() && AllDigits(words[i + 1]))
                ++i;
            continue;
        }
        if (word == "bone" || word == "bones" || word == "jnt" || word == "joint" || word == "bind" ||
            word == "mixamorig" || word == "def" || word == "skel" || word == "node")
            continue;
        // A lone leading `b` is a prefix (`b_spine`), never a word.
        if (word == "b" && i == 0 && words.size() > 1)
            continue;
        if (word == "l" || word == "left" || word == "lf" || word == "lft")
            kept.push_back("l");
        else if (word == "r" || word == "right" || word == "rt" || word == "rgt")
            kept.push_back("r");
        else
            kept.push_back(word);
    }
    std::sort(kept.begin(), kept.end());
    std::string key;
    for (const std::string& word : kept) {
        if (!key.empty())
            key.push_back(' ');
        key += word;
    }
    return key;
}

NodeEquivalence MatchNodes(const wem::Model& target, const wem::Model& source) {
    const wem::NodeTree& ours = target.nodes;
    const wem::NodeTree& theirs = source.nodes;
    NodeEquivalence out;
    out.source.assign(ours.size(), wem::kInvalidNode);
    out.how.assign(ours.size(), NodeMatch::None);
    std::vector<u8> used(theirs.size(), 0);
    const auto assign = [&](u32 t, u32 s, NodeMatch how) {
        out.source[t] = s;
        out.how[t] = how;
        used[s] = 1;
    };
    const auto freeOurs = [&](u32 t) { return TransfersNode(ours.nodes[t]) && out.source[t] == wem::kInvalidNode; };
    const auto freeTheirs = [&](u32 s) { return TransfersNode(theirs.nodes[s]) && !used[s]; };
    const auto trunk = [](wem::RigRole role) { return role == wem::RigRole::Body || role == wem::RigRole::Spine; };
    // Two rig records that read a node differently: HD's foot `bone_leg_left`
    // has the words of StarCraft's thigh `Bone Leg L`.
    const auto disagree = [&](u32 t, u32 s) {
        const wem::NodeRig& a = ours.nodes[t].rig;
        const wem::NodeRig& b = theirs.nodes[s].rig;
        if (a.role == wem::RigRole::None || b.role == wem::RigRole::None)
            return false;
        return !(a.role == b.role || (trunk(a.role) && trunk(b.role))) || a.side != b.side || a.limb != b.limb;
    };

    // 1. The same name, then the same words. First come, first matched: a donor
    // with two nodes of one name gives the first to the first of ours.
    for (const bool byWords : {false, true}) {
        std::unordered_map<std::string, std::vector<u32>> byKey;
        for (u32 s = 0; s < theirs.size(); ++s)
            if (freeTheirs(s)) {
                const std::string key = byWords ? NameKey(theirs.nodes[s].name) : Lower(theirs.nodes[s].name);
                if (!key.empty())
                    byKey[key].push_back(s);
            }
        for (u32 t = 0; t < ours.size(); ++t) {
            if (!freeOurs(t))
                continue;
            const std::string key = byWords ? NameKey(ours.nodes[t].name) : Lower(ours.nodes[t].name);
            const auto found = byKey.find(key);
            if (key.empty() || found == byKey.end())
                continue;
            for (const u32 s : found->second)
                if (!used[s] && !(byWords && disagree(t, s))) {
                    assign(t, s, NodeMatch::Name);
                    break;
                }
        }
    }

    // 2. What the rig record says each bone is. Several of one kind (a spine
    // of three, a spider's legs) pair in order down the tree.
    const std::vector<u32> ourDepth = Depths(ours);
    const std::vector<u32> theirDepth = Depths(theirs);
    // A root pairs with a root: a hit volume or a visibility node at the top of
    // a donor reads as a body too, and is never the one meant.
    const auto isRoot = [](const wem::NodeTree& tree, u32 n) {
        return tree.nodes[n].parent >= tree.size() || tree.nodes[n].parent == n;
    };
    // Body and spine are one trunk: HD stands its pelvis and its turret side by
    // side as two roots, a classic rig chains Root, Pelvis and Chest, and
    // StarCraft hangs `Bone Root` under `Main`.
    const auto kindOf = [&](const wem::NodeTree& tree, u32 n) {
        const wem::NodeRig& rig = tree.nodes[n].rig;
        return std::tuple{trunk(rig.role) ? wem::RigRole::Spine : rig.role, rig.side, rig.limb};
    };
    using Kind = std::tuple<wem::RigRole, wem::RigSide, wem::RigLimb>;
    std::map<Kind, std::pair<std::vector<u32>, std::vector<u32>>> groups;
    for (u32 t = 0; t < ours.size(); ++t)
        if (freeOurs(t) && ours.nodes[t].rig.role != wem::RigRole::None && !IsReference(ours.nodes[t].name))
            groups[kindOf(ours, t)].first.push_back(t);
    for (u32 s = 0; s < theirs.size(); ++s)
        if (freeTheirs(s) && theirs.nodes[s].rig.role != wem::RigRole::None && !IsReference(theirs.nodes[s].name))
            groups[kindOf(theirs, s)].second.push_back(s);
    // What hangs below a node: its legs and its arms. Of several spines the one
    // carrying the legs is the pelvis, whatever its depth: the Reaper's
    // `Bone_Hip` sits beside its `Bone Stomach`, not above it.
    const auto carries = [](const wem::NodeTree& tree, u32 node) {
        u32 limbs = 0;
        for (const u32 below : tree.subtree(node)) {
            const wem::NodeRig& rig = tree.nodes[below].rig;
            if (below != node && rig.role == wem::RigRole::Upper)
                limbs |= rig.limb == wem::RigLimb::Leg ? 1u : rig.limb == wem::RigLimb::Arm ? 2u : 0u;
        }
        return limbs;
    };
    // And how many joints down the nearest of them starts: of two spines both
    // carrying the arms, the chest holds them and the stomach holds the chest.
    const auto reach = [](const wem::NodeTree& tree, const std::vector<u32>& depth, u32 node) {
        u32 nearest = 0;
        for (const u32 below : tree.subtree(node))
            if (below != node && tree.nodes[below].rig.role == wem::RigRole::Upper) {
                const u32 steps = depth[below] - depth[node];
                nearest = nearest == 0 ? steps : std::min(nearest, steps);
            }
        return nearest;
    };
    // A pair that crosses one already made: ours above it, the donor's below.
    const auto crosses = [&](u32 t, u32 s) {
        for (u32 other = 0; other < ours.size(); ++other) {
            const u32 at = out.source[other];
            if (at == wem::kInvalidNode)
                continue;
            if ((IsBelow(ours, t, other) && IsBelow(theirs, at, s)) ||
                (IsBelow(ours, other, t) && IsBelow(theirs, s, at)))
                return true;
        }
        return false;
    };
    // How much of the figure hangs from a node: of HD's two roots the turret,
    // carrying the head and arms, is the one a donor's single root stands for.
    const auto sizeOf = [](const wem::NodeTree& tree, u32 node) {
        i32 count = 0;
        for (const u32 n : tree.subtree(node))
            count += TransfersNode(tree.nodes[n]) ? 1 : 0;
        return count;
    };
    using Score = std::tuple<u32, u32, u32, u32, u32, u32>;
    for (auto& [kind, members] : groups) {
        auto& [mine, donors] = members;
        // Every pair scored, then taken best first, so a node's second choice
        // never takes what another node fits better.
        std::vector<std::tuple<Score, u32, u32>> pairs;
        std::stable_sort(mine.begin(), mine.end(), [&](u32 a, u32 b) { return ourDepth[a] < ourDepth[b]; });
        for (const u32 t : mine) {
            const u32 ourLimbs = carries(ours, t);
            // A pad or a prop is a bone meeting a bone: a donor's visibility
            // helper reads as either. Anything else pairs across kinds (a
            // classic `.mdx` rigs its body in helpers), preferring its own.
            const wem::RigRole role = ours.nodes[t].rig.role;
            const bool sameKindOnly = role == wem::RigRole::Pad || role == wem::RigRole::Prop;
            const i32 ourReach = static_cast<i32>(reach(ours, ourDepth, t));
            const i32 ourSize = sizeOf(ours, t);
            for (const u32 s : donors) {
                const bool sameKind = ours.nodes[t].kind == theirs.nodes[s].kind;
                const u32 theirLimbs = carries(theirs, s);
                // A trunk carrying only the legs is never one carrying only the arms.
                const bool apart = ourLimbs != 0 && theirLimbs != 0 && (ourLimbs & theirLimbs) == 0;
                // A donor root pairs only with a root of ours. Ours may take a
                // trunk node below the donor's root, last: HD's second body
                // root is the pelvis a single-rooted rig hangs lower.
                const bool rootOnly = isRoot(theirs, s) && !isRoot(ours, t);
                const bool lowered = isRoot(ours, t) && !isRoot(theirs, s);
                if (apart || rootOnly || (lowered && !trunk(role)) || (sameKindOnly && !sameKind))
                    continue;
                pairs.emplace_back(
                    Score{lowered ? 1u : 0u, static_cast<u32>(std::popcount(ourLimbs ^ theirLimbs)),
                          static_cast<u32>(std::abs(ourReach - static_cast<i32>(reach(theirs, theirDepth, s)))),
                          sameKind ? 0u : 1u,
                          static_cast<u32>(std::abs(static_cast<i32>(ourDepth[t]) - static_cast<i32>(theirDepth[s]))),
                          static_cast<u32>(std::abs(ourSize - sizeOf(theirs, s)))},
                    t, s);
            }
        }
        std::stable_sort(pairs.begin(), pairs.end(),
                         [](const auto& a, const auto& b) { return std::get<0>(a) < std::get<0>(b); });
        for (const auto& [score, t, s] : pairs)
            if (freeOurs(t) && !used[s] && !crosses(t, s))
                assign(t, s, NodeMatch::Semantic);
    }

    // 3. Down the chains: a matched parent with one free child on each side
    // (a tail, a finger, the next spine joint) pairs them, until nothing moves.
    const std::vector<std::vector<u32>> ourChildren = ChildrenOf(ours);
    const std::vector<std::vector<u32>> theirChildren = ChildrenOf(theirs);
    for (bool moved = true; moved;) {
        moved = false;
        for (u32 p = 0; p < ours.size(); ++p) {
            const u32 s = out.source[p];
            if (s == wem::kInvalidNode)
                continue;
            u32 mine = wem::kInvalidNode;
            u32 mineCount = 0;
            for (const u32 c : ourChildren[p])
                if (freeOurs(c)) {
                    mine = c;
                    ++mineCount;
                }
            u32 donor = wem::kInvalidNode;
            u32 donorCount = 0;
            for (const u32 c : theirChildren[s])
                if (freeTheirs(c)) {
                    donor = c;
                    ++donorCount;
                }
            if (mineCount == 1 && donorCount == 1 && ShareWord(ours.nodes[mine].name, theirs.nodes[donor].name)) {
                assign(mine, donor, NodeMatch::Chain);
                moved = true;
            }
        }
        // And up them: a free node whose matched children all hang from one
        // free donor node is that node (a hip the record calls nothing, over
        // two thighs it does).
        for (u32 p = 0; p < ours.size(); ++p) {
            if (!freeOurs(p))
                continue;
            // Most of them, when more than one: a hip over two thighs and a
            // spine whose donor hangs the spine elsewhere is still the pelvis.
            std::map<u32, u32> votes;
            u32 cast = 0;
            for (const u32 c : ourChildren[p]) {
                const u32 s = out.source[c];
                if (s == wem::kInvalidNode || !TransfersNode(ours.nodes[c]) || theirs.nodes[s].parent >= theirs.size())
                    continue;
                ++votes[theirs.nodes[s].parent];
                ++cast;
            }
            u32 parent = wem::kInvalidNode;
            u32 best = 0;
            for (const auto& [up, count] : votes)
                if (count > best) {
                    best = count;
                    parent = up;
                }
            const bool agreed = best == cast || best >= 2;
            if (cast > 0 && agreed && parent < theirs.size() && freeTheirs(parent)) {
                assign(p, parent, NodeMatch::Chain);
                moved = true;
            }
        }
    }
    return out;
}

NodeEquivalence EquivalenceWithManual(const wem::Model& target, const wem::Model& source,
                                      std::span<const std::pair<std::string, u32>> manual) {
    NodeEquivalence map = MatchNodes(target, source);
    for (const auto& [name, picked] : manual) {
        for (u32 n = 0; n < target.nodes.size(); ++n) {
            if (target.nodes.nodes[n].name != name)
                continue;
            const bool valid = picked < source.nodes.size();
            map.source[n] = valid ? picked : wem::kInvalidNode;
            map.how[n] = valid ? NodeMatch::Manual : NodeMatch::None;
            break;
        }
    }
    return map;
}

std::vector<std::pair<std::string, u32>> CarryManual(const wem::Model& target, const wem::Model& before,
                                                     const wem::Model& after,
                                                     std::span<const std::pair<std::string, u32>> manual) {
    std::vector<std::pair<std::string, u32>> kept;
    if (manual.empty())
        return kept;
    const NodeEquivalence own = MatchNodes(target, before);
    const auto named = [&](u32 node) {
        if (node >= before.nodes.size() || before.nodes.nodes[node].name.empty())
            return wem::kInvalidNode;
        for (u32 n = 0; n < after.nodes.size(); ++n)
            if (TransfersNode(after.nodes.nodes[n]) && after.nodes.nodes[n].name == before.nodes.nodes[node].name)
                return n;
        return wem::kInvalidNode;
    };
    for (const auto& [name, picked] : manual) {
        if (picked < before.nodes.size()) {
            if (const u32 there = named(picked); there != wem::kInvalidNode)
                kept.emplace_back(name, there);
            continue;
        }
        for (u32 n = 0; n < target.nodes.size(); ++n) {
            if (target.nodes.nodes[n].name != name)
                continue;
            if (named(own.source[n]) != wem::kInvalidNode)
                kept.emplace_back(name, wem::kInvalidNode);
            break;
        }
    }
    return kept;
}

// ---- The transfer --------------------------------------------------------------------

std::vector<u32> TransferableClips(const wem::Document& source, u32 sourceModel) {
    std::vector<u32> clips;
    for (u32 c = 0; c < source.clips.size(); ++c) {
        const wem::Clip& clip = source.clips[c];
        if (clip.model == sourceModel && !IsGlobalLoop(clip))
            clips.push_back(c);
    }
    return clips;
}

AnimTransferReport TransferAnimations(wem::Document& target, u32 model, const wem::Document& source,
                                      u32 sourceModel, const NodeEquivalence& map,
                                      const AnimTransferOptions& options, const AnimTransferWatch& watch) {
    AnimTransferReport report;
    std::vector<u32> written; // The channels the bake keyed, which the reduction may touch.
    if (model >= target.models.size() || sourceModel >= source.models.size()) {
        report.refusal = "workshop.refused.no_model";
        return report;
    }
    const wem::Model& donor = source.models[sourceModel];
    const wem::NodeTree& theirs = donor.nodes;
    const u32 ourCount = target.models[model].nodes.size();

    std::vector<u32> clips;
    // Per clip brought: the clip of ours it is written into, if any, and
    // whether our own channels are carried into that one.
    std::vector<u32> destinations;
    std::vector<u8> carries;
    const std::vector<u32> offered = TransferableClips(source, sourceModel);
    if (options.clips.empty())
        clips = offered;
    else
        for (u32 p = 0; p < options.clips.size(); ++p) {
            const u32 c = options.clips[p];
            if (std::find(offered.begin(), offered.end(), c) == offered.end())
                continue;
            u32 into = p < options.into.size() ? options.into[p] : wem::kInvalidIndex;
            if (into >= target.clips.size() || target.clips[into].model != model || IsGlobalLoop(target.clips[into]))
                into = wem::kInvalidIndex;
            clips.push_back(c);
            destinations.push_back(into);
            carries.push_back(p < options.carryInto.size() ? options.carryInto[p] : 1);
        }
    destinations.resize(clips.size(), wem::kInvalidIndex);
    carries.resize(clips.size(), 1);
    if (clips.empty()) {
        report.refusal = "workshop.refused.no_clips";
        return report;
    }

    // Who drives whom, parents first.
    std::vector<u32> driven;
    for (u32 t = 0; t < ourCount && t < map.source.size(); ++t) {
        const u32 s = map.source[t];
        if (s < theirs.size() && TransfersNode(target.models[model].nodes.nodes[t]))
            driven.push_back(t);
    }
    if (driven.empty()) {
        report.refusal = "workshop.refused.no_match";
        return report;
    }
    const std::vector<u32> ourDepth = Depths(target.models[model].nodes);
    std::stable_sort(driven.begin(), driven.end(), [&](u32 a, u32 b) { return ourDepth[a] < ourDepth[b]; });

    // Both rests as the sampler poses them: the frame a node stands in when no
    // key moves it, which is the pose the mesh is bound in.
    const NodePose ourRestPose = PoseNodes(target, model, PoseTime{});
    const std::vector<Matrix44f>& ourRest = ourRestPose.frame;
    const NodePose theirRestPose = PoseNodes(source, sourceModel, PoseTime{});
    const std::vector<Matrix44f>& theirRest = theirRestPose.frame;
    const wem::Model& ourModel = target.models[model];

    // The turn about +Z that faces the donor our way.
    Quaternion facing = Quaternion::identity();
    const Vector3f ourFacing = FacingOf(ourModel, ourRest);
    const Vector3f theirFacing = FacingOf(donor, theirRest);
    if (ourFacing.length() > 0.5f && theirFacing.length() > 0.5f) {
        facing = Arc(theirFacing, ourFacing);
        const f32 sine = cross(theirFacing, ourFacing).z;
        report.facingDegrees = std::atan2(sine, theirFacing.dot(ourFacing)) * 180.0f / kPi;
    }
    std::vector<u32> drivers;
    for (const u32 t : driven)
        drivers.push_back(map.source[t]);
    const f32 ourHeight = HeightOf(ourRest, driven);
    const f32 theirHeight = HeightOf(theirRest, drivers);
    report.heightRatio = theirHeight > 1e-4f && ourHeight > 1e-4f ? ourHeight / theirHeight : 1.0f;

    // The pose each figure's motion is measured from: both Stands' first frame
    // (`fromStand`) when the two are more alike there than in their binds, the
    // binds otherwise. A game's bind is whatever its rig was modelled in, a
    // Reaper's leaning 48 degrees off its stance, and every Stand stands. But
    // two models on one skeleton share a bind and seldom a stance, and a new
    // model's Stand is often its bind: measured from there, an archer's turned
    // hips and feet never reach it.
    const u32 ourStand = StandOf(target, model);
    const u32 theirStand = StandOf(source, sourceModel);
    NodePose ourRefPose = ourRestPose;
    NodePose theirRefPose = theirRestPose;
    if (options.fromStand && ourStand != wem::kInvalidIndex && theirStand != wem::kInvalidIndex) {
        NodePose ourStance = PoseNodes(target, model, PoseTime{ourStand, 0, 0});
        NodePose theirStance = PoseNodes(source, sourceModel, PoseTime{theirStand, 0, 0});
        const auto unlike = [&](const NodePose& mine, const NodePose& other) {
            return Unlikeness(ourModel.nodes, theirs, map.source, driven, mine.frame, other.frame, facing);
        };
        if (unlike(ourStance, theirStance) < unlike(ourRestPose, theirRestPose)) {
            report.fromStand = true;
            ourRefPose = std::move(ourStance);
            theirRefPose = std::move(theirStance);
        }
    }
    const std::vector<Matrix44f>& ourRef = ourRefPose.frame;
    const std::vector<Matrix44f>& theirRef = theirRefPose.frame;

    // Each driven bone's rest, first turned to point where the donor's bone
    // points (`matchBind`). Only a bone with ONE driven child has a direction:
    // a pelvis or a chest points at no one child, and aiming it at the first
    // tips the whole figure.
    const std::vector<std::vector<u32>> ourChildren = ChildrenOf(ourModel.nodes);
    const auto drivenChild = [&](u32 c) {
        return c < map.source.size() && map.source[c] < theirs.size() && TransfersNode(ourModel.nodes.nodes[c]);
    };
    std::vector<Quaternion> ourBind(ourCount, Quaternion::identity());
    for (const u32 t : driven) {
        ourBind[t] = TurnOf(ourRef[t]);
        if (!options.matchBind)
            continue;
        const u32 s = map.source[t];
        u32 child = wem::kInvalidNode;
        u32 count = 0;
        for (const u32 c : ourChildren[t])
            if (drivenChild(c)) {
                child = c;
                ++count;
            }
        if (count != 1 || !IsBelow(theirs, map.source[child], s))
            continue;
        // A bone neither rig record names is a segment only as a link of a
        // chain (a tail, a finger): a jaw over its one lip handle points at
        // nothing, and aiming it opens the mouth.
        const bool named = ourModel.nodes.nodes[t].rig.role != wem::RigRole::None ||
                           theirs.nodes[s].rig.role != wem::RigRole::None;
        if (!named && std::none_of(ourChildren[child].begin(), ourChildren[child].end(), drivenChild))
            continue;
        const Vector3f mine = OriginOf(ourRef[child]) - OriginOf(ourRef[t]);
        const Vector3f theirsDir = Rotated(facing, OriginOf(theirRef[map.source[child]]) - OriginOf(theirRef[s]));
        ourBind[t] = Then(ourBind[t], Arc(mine, theirsDir));
    }

    // The body carries the travel: a driven node either rig calls the body (HD's
    // pelvis and turret move together, whichever donor node each took), or
    // failing that every driven node with no driven ancestor.
    std::vector<u32> roots;
    for (const u32 t : driven)
        if (theirs.nodes[map.source[t]].rig.role == wem::RigRole::Body ||
            ourModel.nodes.nodes[t].rig.role == wem::RigRole::Body)
            roots.push_back(t);
    if (roots.empty())
        for (const u32 t : driven) {
            bool top = true;
            for (const u32 other : driven)
                top = top && !(other != t && IsBelow(ourModel.nodes, t, other));
            if (top)
                roots.push_back(t);
        }

    // Every node parents first, and which of them are driven or carry travel:
    // one pass per sample poses the figure and solves each key against the
    // keys above it, as the sampler will compose them.
    std::vector<u32> order(ourCount);
    for (u32 n = 0; n < ourCount; ++n)
        order[n] = n;
    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) { return ourDepth[a] < ourDepth[b]; });
    std::vector<u32> slot(ourCount, ~0u);
    for (u32 i = 0; i < driven.size(); ++i)
        slot[driven[i]] = i;
    // The body travels through the world when asked to (`rootMotion`); every
    // other bone the donor moves is moved as far under its own parent.
    std::vector<u8> body(ourCount, 0);
    std::vector<u8> travels(ourCount, 0);
    for (const u32 r : roots) {
        body[r] = 1;
        travels[r] = options.rootMotion ? 1 : 0;
    }
    const f32 still = std::max(theirHeight * 1e-4f, 1e-5f);

    // The bake is one step an animation, and its reduction another.
    const u32 steps = static_cast<u32>(clips.size()) * 2;
    const auto stopped = [&] {
        report.cancelled = report.cancelled || (watch.cancelled && watch.cancelled());
        return report.cancelled;
    };

    const f32 step = 1000.0f / static_cast<f32>(std::max<u32>(options.fps, 1));
    const NodePoser theirPoser(source, sourceModel);
    for (u32 n = 0; n < clips.size(); ++n) {
        if (watch.progress)
            watch.progress(n, steps);
        const u32 c = clips[n];
        const u32 destination = destinations[n];
        const wem::Clip& from = source.clips[c];
        // A destination is sampled over its own length: the donor's was fitted to it.
        const u32 durationMs =
            Milliseconds(destination != wem::kInvalidIndex ? target.clips[destination].duration : from.duration);

        std::vector<u32> ms;
        for (f32 at = 0.0f; at < static_cast<f32>(durationMs); at += step)
            ms.push_back(static_cast<u32>(std::lround(at)));
        ms.push_back(durationMs);
        for (const wem::SubTrackContainer& container : from.containers)
            for (const wem::SubTrack& track : container.subTracks)
                for (const f32 time : track.times) {
                    const u32 key = Milliseconds(time);
                    if (key <= durationMs)
                        ms.push_back(key);
                }
        std::sort(ms.begin(), ms.end());
        ms.erase(std::unique(ms.begin(), ms.end()), ms.end());

        std::vector<NodePose> theirPoses;
        theirPoses.reserve(ms.size());
        for (const u32 at : ms) {
            if (stopped())
                return report;
            theirPoses.push_back(theirPoser.At(PoseTime{c, at, static_cast<i32>(at)}));
        }

        u32 landed = wem::kInvalidIndex;
        std::optional<wem::Clip> reference;
        bool sameNamed = false;
        if (destination != wem::kInvalidIndex) {
            // Written into as it is: what our channels play there is the caller's.
            landed = destination;
            ++report.replaced;
            if (carries[n] != 0) {
                u32 named = SameNamed(target, model, from.name);
                if (named == destination)
                    named = wem::kInvalidIndex;
                const u32 stand = named != wem::kInvalidIndex ? named : OurStand(target, model);
                if (stand != wem::kInvalidIndex && stand != destination)
                    reference = target.clips[stand];
                sameNamed = named != wem::kInvalidIndex;
            }
        } else {
            // The clip itself, landed where the mode puts it.
            wem::Clip made;
            made.name = from.name;
            made.model = model;
            made.duration = static_cast<f32>(durationMs) / 1000.0f;
            made.looping = from.looping;
            // New keys, written for the main profile's game.
            made.readRule = wem::RuleOf(wem::GameOf(target.defaultProfile));
            made.containers.emplace_back();
            wem::SetClipRarity(made, wem::ClipRarity(from));
            wem::SetClipMoveSpeed(made, wem::ClipMoveSpeed(from) * (options.rootMotion ? report.heightRatio : 1.0f));
            // What our own channels play in it: our animation of that name, else
            // our Stand, taken before a Union writes over it.
            const u32 named = SameNamed(target, model, from.name);
            const u32 stand = named != wem::kInvalidIndex ? named : OurStand(target, model);
            if (stand != wem::kInvalidIndex)
                reference = target.clips[stand];
            sameNamed = named != wem::kInvalidIndex;
            // A donor with two of one name lands the second beside the first.
            const bool broughtHere =
                std::find(report.landed.begin(), report.landed.end(), named) != report.landed.end();
            landed = options.mode != TransferMode::Add && !broughtHere ? named : wem::kInvalidIndex;
            if (landed != wem::kInvalidIndex) {
                // The animation's place, and the track sets it plays, stay ours.
                made.trackSets = target.clips[landed].trackSets;
                target.clips[landed] = std::move(made);
                ++report.replaced;
            } else {
                landed = static_cast<u32>(target.clips.size());
                target.clips.push_back(std::move(made));
                ++report.added;
            }
        }
        report.landed.push_back(landed);
        // First, so each driven bone is solved under the parents it will play
        // with; the bake then writes over the channels it drives.
        if (reference)
            CarryOwnChannels(target, model, landed, *reference, sameNamed, options.carryVisibility);

        std::vector<Baked> turns(driven.size());
        std::vector<Baked> scales(driven.size());
        std::vector<Baked> moves(driven.size());
        std::vector<u8> scaled(driven.size(), 0);
        // The bones the donor's own translation moves in this clip: a blinking
        // eyelid, a swaying hip. The rest keep whatever ours play.
        std::vector<u8> shifts(driven.size(), 0);
        for (u32 i = 0; i < driven.size(); ++i) {
            turns[i] = {driven[i], kTrsRotation, {}};
            scales[i] = {driven[i], kTrsScale, {}};
            moves[i] = {driven[i], kTrsTranslation, {}};
            const u32 s = map.source[driven[i]];
            if (!body[driven[i]])
                shifts[i] = std::any_of(theirPoses.begin(), theirPoses.end(), [&](const NodePose& pose) {
                    return Carried(theirs, pose, s, theirRefPose.t[s]).length() > still;
                });
        }
        // Until the keys are written, below.
        const NodePoser ourPoser(target, model);
        for (usize k = 0; k < ms.size(); ++k) {
            if (stopped())
                return report;
            // Rest and global loops once; the driven values replace theirs as
            // the pass reaches them.
            NodePose ours = ourPoser.At(PoseTime{landed, ms[k], static_cast<i32>(ms[k])});
            const NodePose& theirPose = theirPoses[k];
            for (const u32 t : order) {
                Recompose(ourModel.nodes, ours, t);
                const u32 i = slot[t];
                if (i == ~0u)
                    continue;
                const u32 s = map.source[t];
                // The donor's world turn away from its rest, faced our way,
                // after our rest: `rest * F^-1 * S_b^-1 * S_t * F`.
                const Quaternion delta = Then(Undone(TurnOf(theirRef[s])), TurnOf(theirPose.frame[s]));
                const Quaternion faced = Then(Then(Undone(facing), delta), facing);
                const Quaternion wanted = Then(ourBind[t], faced);
                const Quaternion now = TurnOf(ours.frame[t]);
                const Matrix44f turn = wem::ToMatrix(Turn(Then(Undone(now), wanted)));
                Quaternion key = Load<Quaternion>(
                    SolveKey(SolveFrameOf(ourModel.nodes, ours, t), KeyTool::Rotate, turn, Vector3f{1, 1, 1}));
                // One hemisphere along the track, or a slerp goes the long way.
                if (!turns[i].values.empty() && key.dot(Load<Quaternion>(turns[i].values.back())) < 0.0f)
                    key = key * -1.0f;
                turns[i].values.push_back(Bytes(key));
                ours.r[t] = key;

                // Scale as the donor's ratio to its own rest, on ours.
                const Vector3f rs = theirRefPose.s[s];
                const Vector3f ts = theirPose.s[s];
                const Vector3f ratio{rs.x != 0.0f ? ts.x / rs.x : 1.0f, rs.y != 0.0f ? ts.y / rs.y : 1.0f,
                                     rs.z != 0.0f ? ts.z / rs.z : 1.0f};
                if ((ratio - Vector3f{1, 1, 1}).length() > 1e-4f)
                    scaled[i] = 1;
                const Vector3f own = ours.s[t];
                const Vector3f scale{own.x * ratio.x, own.y * ratio.y, own.z * ratio.z};
                scales[i].values.push_back(Bytes(scale));
                if (options.scale)
                    ours.s[t] = scale;
                Recompose(ourModel.nodes, ours, t);

                // The travel: a translation moves what hangs below, never how
                // it is turned, so it is solved after the turn.
                if (travels[t]) {
                    const Vector3f travel = OriginOf(theirPose.frame[s]) - OriginOf(theirRef[s]);
                    const Vector3f goal = OriginOf(ourRef[t]) + Rotated(facing, travel) * report.heightRatio;
                    wem::Transform move;
                    move.translation = goal - OriginOf(ours.frame[t]);
                    std::vector<u8> value = SolveKey(SolveFrameOf(ourModel.nodes, ours, t), KeyTool::Move,
                                                     wem::ToMatrix(move), Vector3f{1, 1, 1});
                    ours.t[t] = Load<Vector3f>(value);
                    moves[i].values.push_back(std::move(value));
                    Recompose(ourModel.nodes, ours, t);
                } else if (shifts[i]) {
                    // The donor's own move of this bone, as far in the world,
                    // from where our reference pose stands ours.
                    wem::Transform move;
                    move.translation =
                        Rotated(facing, Carried(theirs, theirPose, s, theirRefPose.t[s])) * report.heightRatio;
                    ours.t[t] = ourRefPose.t[t];
                    Recompose(ourModel.nodes, ours, t);
                    std::vector<u8> value = SolveKey(SolveFrameOf(ourModel.nodes, ours, t), KeyTool::Move,
                                                     wem::ToMatrix(move), Vector3f{1, 1, 1});
                    ours.t[t] = Load<Vector3f>(value);
                    moves[i].values.push_back(std::move(value));
                    Recompose(ourModel.nodes, ours, t);
                }
            }
        }
        for (u32 i = 0; i < driven.size(); ++i) {
            report.keys += WriteBaked(target, model, landed, ms, turns[i], written);
            if (options.scale && scaled[i])
                report.keys += WriteBaked(target, model, landed, ms, scales[i], written);
            if (travels[driven[i]] || shifts[i])
                report.keys += WriteBaked(target, model, landed, ms, moves[i], written);
        }
    }

    // The baked samples reduced by the library, judged as the game reads them
    // and in model space (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.3): the channels
    // the transfer wrote, within the option's share of the height.
    if (options.reduceDegrees > 0.0f && !report.landed.empty() && !written.empty()) {
        wem::KeyReduceOptions reduce;
        reduce.heightShare = options.reduceDegrees * 0.01f;
        reduce.clips = report.landed;
        std::sort(written.begin(), written.end());
        written.erase(std::unique(written.begin(), written.end()), written.end());
        reduce.channels = written;
        reduce.threads = watch.threads;
        reduce.cancelled = watch.cancelled;
        if (watch.progress)
            reduce.progress = [&](u32 done, u32 total) {
                watch.progress(steps / 2 + static_cast<u32>(u64{done} * (steps / 2) / std::max(total, 1u)), steps);
            };
        const wem::KeyReduceReport reduced = wem::ReduceKeys(target, model, reduce);
        const u64 gone = reduced.keysBefore - std::min(reduced.keysAfter, reduced.keysBefore);
        report.keys -= static_cast<u32>(std::min<u64>(gone, report.keys));
        if (stopped())
            return report;
    }

    // Replace: ours the donor brought nothing for go, last first so the
    // indices still to visit stay put. Global loops are no animation.
    if (options.mode == TransferMode::Replace)
        for (u32 c = static_cast<u32>(target.clips.size()); c-- > 0;) {
            const wem::Clip& clip = target.clips[c];
            if (clip.model != model || IsGlobalLoop(clip) ||
                std::find(report.landed.begin(), report.landed.end(), c) != report.landed.end())
                continue;
            RemoveClip(target, model, c);
            for (u32& at : report.landed)
                if (at > c)
                    --at;
            ++report.removed;
        }
    return report;
}

AnimTransferEdit TransferAnimationsEdit(wem::Document& target, u32 model, const wem::Document& source,
                                        u32 sourceModel, const NodeEquivalence& map,
                                        const AnimTransferOptions& options, AnimTransferReport* report,
                                        const AnimTransferWatch& watch) {
    AnimTransferEdit edit;
    if (model >= target.models.size())
        return edit;
    std::vector<wem::Clip> clipsBefore = target.clips;
    wem::AnimChannelTable channelsBefore = target.models[model].animChannels;
    const auto posesOf = [&] {
        std::vector<std::vector<wem::TestPose>> poses;
        for (const wem::Model& each : target.models)
            poses.push_back(each.testPoses);
        return poses;
    };
    std::vector<wem::AnimSet> setsBefore = target.animSets;
    std::vector<std::vector<wem::TestPose>> posesBefore = posesOf();
    AnimTransferReport made = TransferAnimations(target, model, source, sourceModel, map, options, watch);
    if (made.ok()) {
        edit.clipsBefore = std::move(clipsBefore);
        edit.channelsBefore = std::move(channelsBefore);
        edit.setsBefore = std::move(setsBefore);
        edit.posesBefore = std::move(posesBefore);
        edit.clipsAfter = target.clips;
        edit.channelsAfter = target.models[model].animChannels;
        edit.setsAfter = target.animSets;
        edit.posesAfter = posesOf();
    }
    if (report)
        *report = std::move(made);
    return edit;
}

} // namespace whiteout::flakes::edit

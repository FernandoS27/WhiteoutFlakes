#include "edit/tvanim.h"

#include "edit/anim_curves.h"
#include "edit/anim_key_ops.h"
#include "edit/edit_session.h"
#include "edit/tvanim_edits.h"
#include "edit/timeline_state.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;

constexpr TvTrack kTracks[kTvTracks] = {TvTrack::Translation, TvTrack::Rotation, TvTrack::Scale};
constexpr const char* kTrackNames[kTvTracks] = {"track.uv_translation", "track.uv_rotation", "track.uv_scale"};
/// MDX's layer flag for a sphere-mapped layer, which reads no UV set.
constexpr u32 kSphereEnvMap = 0x2;
/// A gesture that leaves every value this close to the press moved nothing.
constexpr f32 kStill = 1e-6f;

usize IndexOf(TvTrack track) {
    return static_cast<usize>(track);
}

const wem::Material* MaterialOf(const wem::Document& document, u32 model, const TvSubject& subject) {
    if (model >= document.models.size())
        return nullptr;
    const wem::ProfileMaterialSet* set = document.models[model].setFor(subject.profile);
    return set && subject.material < set->materials.size() ? &set->materials[subject.material] : nullptr;
}

/// The fixed transform @p subject's ordinal samples through: the identity on a
/// material with a block, which has none.
wem::Matrix3x2f FixedTransformOf(const wem::Document& document, u32 model, const TvSubject& subject) {
    const wem::Material* material = MaterialOf(document, model, subject);
    if (!material || material->hasNative())
        return {};
    const wem::TextureInput* input = material->Common().inputAt(subject.ordinal);
    return input ? input->uvTransform : wem::Matrix3x2f{};
}

/// @p track's channel, looked up now: a gesture appends one and takes it back
/// every frame, so an id kept on the subject can be stale.
const wem::AnimChannel* ChannelOf(const wem::Document& document, u32 model, const TvSubject& subject, TvTrack track) {
    if (model >= document.models.size() || !subject.HasFeature())
        return nullptr;
    return FindChannel(document.models[model], subject.rows[IndexOf(track)].target);
}

wem::geom::AttrType TypeOf(const wem::Document& document, u32 model, const TvSubject& subject, TvTrack track) {
    const wem::AnimChannel* channel = ChannelOf(document, model, subject, track);
    return channel ? channel->valueType : subject.rows[IndexOf(track)].type;
}

/// One key's value bytes: the value comes first, ahead of a smooth key's
/// tangents.
std::span<const u8> KeyValue(const wem::SubTrack& track, wem::geom::AttrType type, usize key) {
    const usize size = geom::AttrTypeSize(type);
    const usize stride = wem::ValuesPerKey(track.interp) * size;
    if ((key + 1) * stride > track.values.size())
        return {};
    return std::span<const u8>(track.values.data() + key * stride, size);
}

/// @p radians as the turn the game plays between two keys that far apart on a
/// track that goes the short way round: folded into (-pi, pi].
f32 ShortWay(f32 radians) {
    constexpr f32 kTwoPi = 6.283185307179586f;
    f32 r = std::fmod(radians, kTwoPi);
    if (r > kTwoPi * 0.5f)
        r -= kTwoPi;
    else if (r <= -kTwoPi * 0.5f)
        r += kTwoPi;
    return r;
}

/// How far @p to is from @p from as the game plays the span: the short way
/// where a wider turn has to be cut, the plain difference where it does not.
f32 SpanBetween(const TvGame& game, wem::geom::AttrType type, f32 from, f32 to) {
    return game.widestTurn(type) > 0.0f ? ShortWay(to - from) : to - from;
}

bool Stepped(const wem::Document& document, u32 model, u32 clip, const wem::AnimChannel* channel) {
    if (!channel || clip >= document.clips.size())
        return false;
    if (const wem::SubTrack* track = FindSubTrack(document.clips[clip], channel->id))
        return track->interp == wem::Interpolation::Step;
    return ControllerOf(document, model, *channel) == Controller::Step;
}

bool Near(const TvValues& a, const TvValues& b) {
    return std::fabs(a.translation.x - b.translation.x) <= kStill &&
           std::fabs(a.translation.y - b.translation.y) <= kStill && std::fabs(a.angle - b.angle) <= kStill &&
           std::fabs(a.scale.x - b.scale.x) <= kStill && std::fabs(a.scale.y - b.scale.y) <= kStill;
}

/// Where the cut @p share of the way from @p fromMs to @p toMs lands.
u32 CutMs(u32 fromMs, u32 toMs, f32 share) {
    return fromMs + static_cast<u32>(static_cast<f32>(toMs - fromMs) * share + 0.5f);
}

/// @p from to @p to on @p channel's track in @p clip cut into @p spans equal
/// turns: the keys between, each @p before where it is the track's first.
u32 WriteInBetweens(wem::Document& document, u32 model, const TvGame& game, u32 clip, const TrackRow& row,
                    wem::geom::AttrType type, u32 fromMs, f32 fromAngle, u32 toMs, f32 span, u32 spans,
                    std::span<const u8> before) {
    if (toMs <= fromMs)
        return 0;
    // A key a millisecond, at most: the file's clock has no finer step.
    spans = std::min(spans, toMs - fromMs);
    u32 written = 0;
    for (u32 i = 1; i < spans; ++i) {
        const f32 share = static_cast<f32>(i) / static_cast<f32>(spans);
        const u32 at = CutMs(fromMs, toMs, share);
        if (at <= fromMs || at >= toMs)
            continue;
        const std::vector<u8> value = game.encode(TvTrack::Rotation, type, Vector2f{fromAngle + span * share, 0.0f});
        WriteTrackKey(document, model, clip, row.target, type, at, value, before);
        ++written;
    }
    return written;
}

/// §5.4, a turn about a pivot: Translation's keys over the span behind the
/// playhead, so that the game turns the set about @p about there and not only
/// at the playhead. Each holds what the track showed at its time carried
/// through its share of the turn: one where the span starts, which keeps the
/// picture there, one with each of the rotation's @p spans cuts, and the
/// track's own keys inside the span. All read before the first is written.
void WriteCarried(wem::Document& document, u32 model, const TvGame& game, const TvGesture& gesture, f32 turned,
                  const Vector2f& about, u32 spans) {
    const u32 clip = gesture.keys.clip;
    const u32 fromMs = gesture.previousMs;
    const u32 toMs = gesture.ms;
    if (toMs <= fromMs)
        return;
    spans = std::min(spans, toMs - fromMs);
    std::map<u32, f32> shares{{fromMs, 0.0f}};
    for (u32 i = 1; i < spans; ++i) {
        const f32 share = static_cast<f32>(i) / static_cast<f32>(spans);
        if (const u32 at = CutMs(fromMs, toMs, share); at > fromMs && at < toMs)
            shares.emplace(at, share);
    }
    if (const wem::AnimChannel* channel = ChannelOf(document, model, gesture.subject, TvTrack::Translation))
        for (const u32 at : KeyTimes(document, clip, channel->id))
            if (at > fromMs && at < toMs)
                shares.emplace(at, static_cast<f32>(at - fromMs) / static_cast<f32>(toMs - fromMs));

    std::vector<std::pair<u32, Vector2f>> keys;
    keys.reserve(shares.size());
    for (const auto& [at, share] : shares) {
        const PoseTime when{clip, at, gesture.globalMs + static_cast<i32>(at) - static_cast<i32>(toMs)};
        TvValues base = SampleTv(document, model, game, gesture.subject, when);
        // The angle as the game plays the span: a sample cannot say more than
        // half a circle.
        base.angle = gesture.previousAngle + gesture.pressFromPrevious * share;
        keys.emplace_back(at, game.turn(base, turned * share, about).translation);
    }
    const TrackRow& row = gesture.subject.rows[IndexOf(TvTrack::Translation)];
    const wem::geom::AttrType type = TypeOf(document, model, gesture.subject, TvTrack::Translation);
    for (const auto& [at, value] : keys)
        WriteTrackKey(document, model, clip, row.target, type, at, game.encode(TvTrack::Translation, type, value),
                      gesture.before[IndexOf(TvTrack::Translation)]);
}

} // namespace

wem::Channel TvChannel(TvTrack track) {
    switch (track) {
    case TvTrack::Rotation:
        return wem::Channel::UvRotate;
    case TvTrack::Scale:
        return wem::Channel::UvScale;
    default:
        return wem::Channel::UvTranslate;
    }
}

Vector2f TvComponent(const TvValues& values, TvTrack track) {
    switch (track) {
    case TvTrack::Rotation:
        return Vector2f{values.angle, 0.0f};
    case TvTrack::Scale:
        return values.scale;
    default:
        return values.translation;
    }
}

void SetTvComponent(TvValues& values, TvTrack track, const Vector2f& value) {
    switch (track) {
    case TvTrack::Rotation:
        values.angle = value.x;
        break;
    case TvTrack::Scale:
        values.scale = value;
        break;
    default:
        values.translation = value;
        break;
    }
}

const char* TvRefusalKey(TvRefusal refusal) {
    switch (refusal) {
    case TvRefusal::NoUvSet:
        return "tvanim.refuse.no_uv";
    case TvRefusal::OtherMap:
        return "tvanim.refuse.other_map";
    default:
        return nullptr;
    }
}

const TvLayer* FindTvLayer(std::span<const TvLayer> layers, u32 ordinal) {
    for (const TvLayer& layer : layers)
        if (layer.ordinal == ordinal)
            return &layer;
    return nullptr;
}

TvSubject ResolveTvSubject(const wem::Document& document, u32 model, const TvGame& game, wem::ProfileId profile,
                           u32 slot, u32 ordinal) {
    TvSubject subject;
    subject.profile = profile;
    subject.slot = slot;
    subject.ordinal = ordinal;
    if (model >= document.models.size())
        return subject;
    const wem::Model& source = document.models[model];
    const wem::ProfileMaterialSet* set = source.setFor(profile);
    const wem::Material* material = wem::Resolve(source, slot, profile);
    if (!set || !material)
        return subject;
    const wem::CommonMaterial& common = material->Common();
    const auto* block = std::get_if<wem::native::MdxMaterial>(&material->Native());
    const u32 ordinals = block ? static_cast<u32>(block->layers.size()) : common.ordinalCount();
    if (ordinal >= ordinals)
        return subject;
    subject.material = static_cast<u32>(material - set->materials.data());

    for (const wem::MaterialFeature& feature : common.features) {
        const wem::UvAnimationFeature* uv = feature.uvAnimation();
        if (!uv || feature.layer != ordinal)
            continue;
        subject.feature = feature.id;
        subject.rateScroll = uv->scrollRate.x != 0.0f || uv->scrollRate.y != 0.0f;
        subject.rateTurn = uv->rotateRate != 0.0f;
        subject.rateScale = uv->scaleRate.x != 0.0f || uv->scaleRate.y != 0.0f;
        break;
    }
    for (const TvTrack track : kTracks) {
        TrackRow& row = subject.rows[IndexOf(track)];
        row.target.kind = wem::TrackTarget::Kind::MaterialFeature;
        row.target.material.profile = profile;
        row.target.material.slot = slot;
        row.target.material.look = 0;
        row.target.sub = subject.HasFeature() ? subject.feature : 0;
        row.target.channel = TvChannel(track);
        row.nameKey = kTrackNames[IndexOf(track)];
        row.sectionKey = "track.texture_animation";
        const wem::AnimChannel* channel = subject.HasFeature() ? FindChannel(source, row.target) : nullptr;
        row.type = channel ? channel->valueType : game.trackType(track);
        row.channel = channel ? channel->id : kNoChannel;
    }

    // What the ordinal samples: the block's layer where there is one, since a
    // common view over HD layers numbers its maps, not its layers.
    if (block) {
        const wem::native::MdxLayer& layer = block->layers[ordinal];
        if ((static_cast<u32>(layer.shadingFlags) & kSphereEnvMap) == 0)
            subject.uvSet = layer.coordId;
        subject.texture = ColourMapOfLayer(layer);
        // MDX keeps wrap on the texture, not the layer.
        if (subject.texture < document.textures.size()) {
            subject.wrapU = (document.textures[subject.texture].flags & 0x1u) != 0;
            subject.wrapV = (document.textures[subject.texture].flags & 0x2u) != 0;
        }
    } else if (const wem::TextureInput* input = common.inputAt(ordinal)) {
        if (input->mapping == wem::UVMappingMode::ExplicitUV)
            subject.uvSet = input->uvSet;
        subject.texture = input->texture;
        subject.wrapU = input->wrapU == wem::WrapMode::Repeat;
        subject.wrapV = input->wrapV == wem::WrapMode::Repeat;
        subject.unplayable = game.unplayable(input->uvTransform);
    }
    if (subject.texture >= document.textures.size())
        subject.texture = wem::kInvalidIndex;

    for (u32 m = 0; m < source.meshes.size(); ++m)
        for (const wem::MeshSection& section : source.meshes[m].sections)
            if (section.materialSlot == slot) {
                subject.meshes.push_back(m);
                break;
            }

    const std::vector<TvLayer> layers = game.layers(document, model, profile, slot);
    if (const TvLayer* listed = FindTvLayer(layers, ordinal)) {
        subject.layer = listed->layer;
        subject.otherMap = listed->otherMap;
        subject.refusal = listed->refusal;
    } else {
        // An ordinal no layer of the file stands on: a map of a layer another
        // map already speaks for.
        subject.refusal = TvRefusal::OtherMap;
    }
    if (!subject.uvSet)
        subject.refusal = TvRefusal::NoUvSet;
    return subject;
}

void TvSetBounds(const wem::Document& document, u32 model, const TvSubject& subject, Vector2f& low, Vector2f& high) {
    low = Vector2f{0.0f, 0.0f};
    high = Vector2f{1.0f, 1.0f};
    if (model >= document.models.size() || !subject.uvSet)
        return;
    bool any = false;
    for (const u32 m : subject.meshes) {
        const wem::Mesh& mesh = document.models[model].meshes[m];
        if (!mesh.hasConnectivity())
            continue;
        const geom::Topology& topology = mesh.topology();
        const std::span<const Vector2f> uvs =
            mesh.attributes.get<const Vector2f>(geom::names::uv(*subject.uvSet), geom::Domain::Halfedge);
        for (u32 f = 0; f < topology.faceCount(); ++f) {
            if (topology.isDeleted(geom::FaceId(f)))
                continue;
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                if (h.value() >= uvs.size())
                    continue;
                const Vector2f& p = uvs[h.value()];
                if (!any) {
                    low = high = p;
                    any = true;
                }
                low = Vector2f{std::min(low.x, p.x), std::min(low.y, p.y)};
                high = Vector2f{std::max(high.x, p.x), std::max(high.y, p.y)};
            }
        }
    }
}

TvValues SampleTv(const wem::Document& document, u32 model, const TvGame& game, const TvSubject& subject,
                  const PoseTime& when) {
    TvValues values;
    if (!subject.Valid() || model >= document.models.size())
        return values;
    // Where nothing keys a track it rests at the layer's fixed transform
    // (§1.6): the sampler's own rest for a channel, and the same reading here
    // for a track with none.
    const wem::Matrix3x2f fixed = FixedTransformOf(document, model, subject);
    if (!game.unplayable(fixed))
        values = game.fixed(fixed);
    for (const TvTrack track : kTracks) {
        const wem::AnimChannel* channel = ChannelOf(document, model, subject, track);
        if (!channel)
            continue;
        const std::vector<u8> bytes = SampleChannel(document, model, *channel, when);
        SetTvComponent(values, track, game.decode(track, channel->valueType, bytes));
    }
    return values;
}

u8 TvTracksOf(const TvGame& game, TvTool tool, const Vector2f& pivot) {
    if (tool == TvTool::Move)
        return TvBit(TvTrack::Translation);
    const u8 own = TvBit(tool == TvTool::Rotate ? TvTrack::Rotation : TvTrack::Scale);
    const Vector2f centre = game.centre();
    const bool about = std::fabs(pivot.x - centre.x) <= kStill && std::fabs(pivot.y - centre.y) <= kStill;
    return about ? own : static_cast<u8>(own | TvBit(TvTrack::Translation));
}

KeyGate CanKeyTv(const wem::Document& document, u32 model, const TvSubject& subject, u32 clip, TvTrack track) {
    return CanKeyTrack(document, model, clip, subject.rows[IndexOf(track)].target);
}

TvGate CanTvGesture(const wem::Document& document, u32 model, const TvSubject& subject, u32 clip, u8 tracks) {
    TvGate gate;
    if (!subject.Valid() || !subject.HasFeature() || subject.refusal != TvRefusal::None) {
        gate.why = TvGate::Why::NoTextureAnimation;
        return gate;
    }
    for (const TvTrack track : kTracks) {
        if (!(tracks & TvBit(track)))
            continue;
        gate.track = track;
        if (subject.RateDrives(track)) {
            gate.why = TvGate::Why::Rate;
            return gate;
        }
        gate.key = CanKeyTv(document, model, subject, clip, track);
        if (!gate.key.ok()) {
            gate.why = TvGate::Why::Key;
            return gate;
        }
    }
    return gate;
}

TvGate BeginTvGesture(wem::Document& document, u32 model, const TvGame& game, const TvSubject& subject, u32 clip,
                      const PoseTime& when, u32 ms, u8 tracks, TvGesture& gesture) {
    gesture = {};
    const TvGate gate = CanTvGesture(document, model, subject, clip, tracks);
    if (!gate.ok())
        return gate;
    gesture.subject = subject;
    gesture.tracks = tracks;
    gesture.press = SampleTv(document, model, game, subject, when);
    gesture.written = gesture.press;
    for (const TvTrack track : kTracks)
        gesture.before[IndexOf(track)] =
            game.encode(track, TypeOf(document, model, subject, track), TvComponent(gesture.press, track));

    // Captured on the press and detached for the first edit; every frame
    // writes over this base (ANIM §5.4).
    gesture.keys = BeginKeyDrag(document, model, clip);
    gesture.ms = std::min(ms, ClipMs(document.clips[clip]));
    gesture.globalMs = when.globalMs;

    // The rotation key a turn is counted from (§5.4): the one before the
    // playhead, or the key at 0 that a track's first key away from 0 brings.
    if (tracks & TvBit(TvTrack::Rotation)) {
        const wem::AnimChannel* channel = ChannelOf(document, model, subject, TvTrack::Rotation);
        const wem::SubTrack* track = channel ? FindSubTrack(document.clips[clip], channel->id) : nullptr;
        gesture.steppedTurn = Stepped(document, model, clip, channel);
        if (track && !track->times.empty()) {
            for (usize k = 0; k < track->times.size(); ++k) {
                const u32 at = Milliseconds(track->times[k]);
                const std::span<const u8> value = KeyValue(*track, channel->valueType, k);
                if (track->times[k] < -1e-4f || at >= gesture.ms || value.empty())
                    continue;
                gesture.hasPrevious = true;
                gesture.previousMs = at;
                gesture.previousAngle = game.decode(TvTrack::Rotation, channel->valueType, value).x;
            }
        } else if (gesture.ms > 0) {
            gesture.hasPrevious = true;
            gesture.previousMs = 0;
            gesture.previousAngle = gesture.press.angle;
        }
        if (gesture.hasPrevious)
            gesture.pressFromPrevious = SpanBetween(game, TypeOf(document, model, subject, TvTrack::Rotation),
                                                    gesture.previousAngle, gesture.press.angle);
    }
    gesture.open = true;
    return gate;
}

void TrackTvGesture(wem::Document& document, u32 model, const TvGame& game, TvGesture& gesture,
                    const TvValues& values, f32 turned, const Vector2f* about) {
    if (!gesture.open)
        return;
    ResetKeyDrag(document, model, gesture.keys);
    gesture.inBetweens = 0;
    const u32 clip = gesture.keys.clip;
    // The cuts of the span behind the playhead (§5.4): what the rotation needs
    // to be played the way round it was dragged, and more where the turn is
    // about a pivot, whose Translation keys then share them.
    const bool turns = (gesture.tracks & TvBit(TvTrack::Rotation)) && gesture.hasPrevious && !gesture.steppedTurn;
    const bool carried = turns && about && (gesture.tracks & TvBit(TvTrack::Translation));
    const f32 span = gesture.pressFromPrevious + turned;
    u32 spans = turns ? game.turnSpans(TypeOf(document, model, gesture.subject, TvTrack::Rotation), span) : 1;
    if (carried) {
        if (const f32 widest = game.widestTurnAbout(*about); widest > 0.0f)
            spans = std::max(spans, static_cast<u32>(std::ceil(std::fabs(turned) / widest - 1e-4f)));
        WriteCarried(document, model, game, gesture, turned, *about, spans);
    }
    for (const TvTrack track : kTracks) {
        if (!(gesture.tracks & TvBit(track)))
            continue;
        const TrackRow& row = gesture.subject.rows[IndexOf(track)];
        const wem::geom::AttrType type = TypeOf(document, model, gesture.subject, track);
        const std::vector<u8>& before = gesture.before[IndexOf(track)];
        if (track == TvTrack::Rotation && turns)
            gesture.inBetweens = WriteInBetweens(document, model, game, clip, row, type, gesture.previousMs,
                                                 gesture.previousAngle, gesture.ms, span, spans, before);
        WriteTrackKey(document, model, clip, row.target, type, gesture.ms,
                      game.encode(track, type, TvComponent(values, track)), before);
    }
    gesture.written = values;
    gesture.turned = turned;
    gesture.moved = true;
}

AnimEdit EndTvGesture(wem::Document& document, u32 model, TvGesture& gesture) {
    AnimEdit edit;
    if (!gesture.open)
        return edit;
    // Decided on the values and not on the diff: the first write detaches the
    // clip, and a drag away and back would otherwise leave an entry that
    // undoes to the same picture.
    const bool still = !gesture.moved || (Near(gesture.written, gesture.press) && std::fabs(gesture.turned) <= kStill);
    if (still)
        CancelKeyDrag(document, model, gesture.keys);
    else
        edit = DiffClips(document, model, gesture.keys.before);
    gesture = {};
    return edit;
}

void CancelTvGesture(wem::Document& document, u32 model, TvGesture& gesture) {
    if (gesture.open)
        CancelKeyDrag(document, model, gesture.keys);
    gesture = {};
}

bool TvShortWayAhead(const wem::Document& document, u32 model, const TvGame& game, const TvSubject& subject, u32 clip,
                     u32 ms, u32* fromMs, u32* toMs) {
    if (clip >= document.clips.size())
        return false;
    const wem::AnimChannel* channel = ChannelOf(document, model, subject, TvTrack::Rotation);
    const wem::SubTrack* track = channel ? FindSubTrack(document.clips[clip], channel->id) : nullptr;
    const f32 widest = channel ? game.widestTurn(channel->valueType) : 0.0f;
    if (!track || widest <= 0.0f || track->interp == wem::Interpolation::Step)
        return false;
    // The span the playhead is in: from the last key at or before it.
    usize from = track->times.size();
    for (usize k = 0; k < track->times.size(); ++k)
        if (track->times[k] >= -1e-4f && Milliseconds(track->times[k]) <= ms)
            from = k;
    if (from + 1 >= track->times.size())
        return false;
    const std::span<const u8> a = KeyValue(*track, channel->valueType, from);
    const std::span<const u8> b = KeyValue(*track, channel->valueType, from + 1);
    if (a.empty() || b.empty())
        return false;
    const f32 span = ShortWay(game.decode(TvTrack::Rotation, channel->valueType, b).x -
                              game.decode(TvTrack::Rotation, channel->valueType, a).x);
    if (fromMs)
        *fromMs = Milliseconds(track->times[from]);
    if (toMs)
        *toMs = Milliseconds(track->times[from + 1]);
    return std::fabs(span) > widest + 1e-4f;
}

AnimEdit AddTvInBetweens(wem::Document& document, u32 model, const TvGame& game, const TvSubject& subject, u32 clip,
                         u32 ms) {
    u32 fromMs = 0;
    u32 toMs = 0;
    if (!TvShortWayAhead(document, model, game, subject, clip, ms, &fromMs, &toMs) ||
        !CanKeyTv(document, model, subject, clip, TvTrack::Rotation).ok())
        return {};
    const wem::AnimChannel* channel = ChannelOf(document, model, subject, TvTrack::Rotation);
    const wem::geom::AttrType type = channel->valueType;
    const TrackRow& row = subject.rows[IndexOf(TvTrack::Rotation)];
    const AnimCapture capture = CaptureClips(document, model, {clip});
    // Read before the first write: a detach reorders nothing, but the track's
    // storage moves.
    const PoseTime at{clip, fromMs, static_cast<i32>(fromMs)};
    const PoseTime to{clip, toMs, static_cast<i32>(toMs)};
    const f32 fromAngle = game.decode(TvTrack::Rotation, type, SampleChannel(document, model, *channel, at)).x;
    const f32 toAngle = game.decode(TvTrack::Rotation, type, SampleChannel(document, model, *channel, to)).x;
    const f32 span = ShortWay(toAngle - fromAngle);
    const std::vector<u8> before = game.encode(TvTrack::Rotation, type, Vector2f{fromAngle, 0.0f});
    WriteInBetweens(document, model, game, clip, row, type, fromMs, fromAngle, toMs, span,
                    game.turnSpans(type, span), before);
    return DiffClips(document, model, capture);
}

std::vector<TrackLane> TvLanes(wem::ProfileId profile, u32 slot, u32 feature) {
    std::vector<TrackLane> lanes;
    for (const TvTrack track : kTracks) {
        TrackLane lane;
        lane.target.kind = wem::TrackTarget::Kind::MaterialFeature;
        lane.target.material.profile = profile;
        lane.target.material.slot = slot;
        lane.target.material.look = 0;
        lane.target.sub = feature;
        lane.target.channel = TvChannel(track);
        lane.kind = TvBit(track);
        lanes.push_back(lane);
    }
    return lanes;
}

std::vector<TrackLane> TvLanesOf(const wem::Document& document, u32 model, wem::ProfileId profile,
                                 const TimelineState& timeline) {
    if (timeline.subject != TimelineSubject::TextureAnimation || model >= document.models.size())
        return {};
    const wem::Material* material = wem::Resolve(document.models[model], timeline.subjectSlot, profile);
    if (!material)
        return {};
    for (const wem::MaterialFeature& feature : material->Common().features)
        if (feature.id == timeline.subjectFeature && feature.uvAnimation())
            return TvLanes(profile, timeline.subjectSlot, timeline.subjectFeature);
    return {};
}

TvSubject TvSubjectOf(const wem::Document& document, u32 model, const TvGame& game, wem::ProfileId profile,
                      const TimelineState& timeline) {
    if (timeline.subject != TimelineSubject::TextureAnimation || model >= document.models.size())
        return {};
    const wem::Material* material = wem::Resolve(document.models[model], timeline.subjectSlot, profile);
    if (!material)
        return {};
    for (const wem::MaterialFeature& feature : material->Common().features)
        if (feature.id == timeline.subjectFeature && feature.uvAnimation())
            return ResolveTvSubject(document, model, game, profile, timeline.subjectSlot, feature.layer);
    return {};
}

void TakeTrackBar(TimelineState& timeline, const TvSubject& subject) {
    if (!subject.HasFeature())
        return;
    if (timeline.subject == TimelineSubject::TextureAnimation && timeline.subjectSlot == subject.slot &&
        timeline.subjectFeature == subject.feature)
        return;
    timeline.subject = TimelineSubject::TextureAnimation;
    timeline.subjectSlot = subject.slot;
    timeline.subjectFeature = subject.feature;
    timeline.keys.clear();
}

void GiveTrackBarBack(TimelineState& timeline) {
    if (timeline.subject == TimelineSubject::Nodes)
        return;
    timeline.subject = TimelineSubject::Nodes;
    timeline.keys.clear();
}

AnimEdit SetTvKeys(wem::Document& document, u32 model, const TvGame& game, const TvSubject& subject, u32 clip,
                   const PoseTime& when, u32 ms, u8 filter) {
    if (!IsModelClip(document, model, clip) || !subject.Valid() || !subject.HasFeature())
        return {};
    const TvValues values = SampleTv(document, model, game, subject, when);
    const AnimCapture capture = CaptureClips(document, model, {clip});
    for (const TvTrack track : kTracks) {
        if (!(filter & TvBit(track)) || subject.RateDrives(track) ||
            !CanKeyTv(document, model, subject, clip, track).ok())
            continue;
        const wem::geom::AttrType type = TypeOf(document, model, subject, track);
        const std::vector<u8> now = game.encode(track, type, TvComponent(values, track));
        WriteTrackKey(document, model, clip, subject.rows[IndexOf(track)].target, type, ms, now, now,
                      /*onCurve=*/true);
    }
    return DiffClips(document, model, capture);
}

AnimEdit SetTvController(wem::Document& document, u32 model, u32 channel, bool stepped) {
    std::vector<u32> clips;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model && FindSubTrack(document.clips[c], channel))
            clips.push_back(c);
    if (clips.empty())
        return {};
    const AnimCapture capture = CaptureClips(document, model, clips);
    for (const u32 c : clips) {
        // A controller change is a key edit; a global loop is never detached.
        Detach(document, model, c);
        for (wem::SubTrackContainer& container : document.clips[c].containers)
            for (wem::SubTrack& track : container.subTracks)
                if (track.channel == channel && wem::ValuesPerKey(track.interp) == 1)
                    track.interp = stepped ? wem::Interpolation::Step : wem::Interpolation::Linear;
    }
    return DiffClips(document, model, capture);
}

TvRemoveEffect PreviewTvRemove(const wem::Document& document, u32 model, const TvSubject& subject) {
    TvRemoveEffect effect;
    effect.rate = subject.AnyRate();
    std::set<u32> clips;
    for (const TvTrack track : kTracks) {
        const wem::AnimChannel* channel = ChannelOf(document, model, subject, track);
        if (!channel)
            continue;
        const ChannelKeying keying = ClipsKeying(document, model, channel->id);
        effect.keys += keying.Keys();
        for (const ChannelKeying::Clip& clip : keying.animations)
            clips.insert(clip.clip);
        for (const ChannelKeying::Clip& clip : keying.loops)
            clips.insert(clip.clip);
    }
    effect.clips = static_cast<u32>(clips.size());
    return effect;
}

TvRemoveEdits RemoveTextureAnimation(wem::Document& document, u32 model, const TvSubject& subject) {
    TvRemoveEdits out;
    if (model >= document.models.size() || !subject.Valid() || !subject.HasFeature())
        return out;
    // Each channel to None first: its sub-track leaves every clip, global
    // loops included (CURVE §6.2).
    for (const TvTrack track : kTracks) {
        const wem::AnimChannel* channel = ChannelOf(document, model, subject, track);
        if (!channel)
            continue;
        AnimEdit none = SetController(document, model, channel->id, Controller::None);
        if (!none.empty())
            out.tracks.push_back(std::move(none));
    }
    wem::ProfileMaterialSet* set = document.models[model].setFor(subject.profile);
    if (!set || subject.material >= set->materials.size())
        return out;
    MaterialCapture before = CaptureMaterial(document, model, subject.profile, subject.material);
    wem::Material& material = set->materials[subject.material];
    const wem::NativeSync sync = material.sync();
    wem::RemoveFeature(document.models[model], subject.profile, subject.material, subject.feature);
    // The block says nothing about UV motion, so it is as true without the
    // feature as it was with it: `AddTextureAnimation` adds one the same way.
    if (material.hasNative() && sync == wem::NativeSync::InSync)
        material.SetNativeInSync(wem::NativeMaterial(material.Native()));
    else if (material.hasNative() && sync == wem::NativeSync::NativeAuthoritative)
        material.SetNativeAuthoritative(wem::NativeMaterial(material.Native()));
    out.material = MakeMaterialValueEdit(document, model, std::move(before));
    return out;
}

bool CommitTvRemove(EditSession& session, const TvSubject& subject, const std::string& label) {
    if (!subject.Valid() || !subject.HasFeature())
        return false;
    // Inside a caller's group (a command's, a batch's) the entries are its.
    const bool own = !session.GroupOpen();
    if (own)
        session.BeginGroup(label);
    TvRemoveEdits edits = RemoveTextureAnimation(session.Document(), session.ModelIndex(), subject);
    for (AnimEdit& track : edits.tracks)
        session.Commit(std::move(track));
    if (!edits.material.empty())
        session.Commit(std::move(edits.material));
    if (own)
        session.EndGroup();
    return true;
}

bool CommitTvConvert(EditSession& session, const TvGame& game, const TvSubject& subject, const std::string& label) {
    if (!subject.Valid() || !subject.HasFeature() || !subject.AnyRate())
        return false;
    const bool own = !session.GroupOpen();
    if (own)
        session.BeginGroup(label);
    TvConvertEdits edits = game.convert(session.Document(), session.ModelIndex(), subject);
    if (!edits.loop.empty())
        session.Commit(std::move(edits.loop));
    if (!edits.keys.empty())
        session.Commit(std::move(edits.keys));
    if (!edits.material.empty())
        session.Commit(std::move(edits.material));
    if (own)
        session.EndGroup();
    return true;
}

} // namespace whiteout::flakes::edit

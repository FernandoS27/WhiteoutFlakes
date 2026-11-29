// Warcraft III's part of the TVAnim Editor (EDIT_MODE_TVANIM_DESIGN.md §1.7):
// the one place the tool knows that a `TextureAnimation` composes
// `uv' = R * S * (uv + T - c) + c`, that a drawn layer has one such matrix,
// that two rotation keys are joined the short way round, and that a constant
// rate reaches the file as keys on a global sequence. The arithmetic itself is
// WhiteoutLib's (`wem/anim/mdx_uv.h`), which `toMdx` and the rests call too.

#include "edit/anim_clips.h"
#include "edit/edit_scope.h"
#include "edit/tvanim.h"
#include "edit/tvanim_edits.h"

#include <whiteout/models/wem/anim/mdx_uv.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

namespace mdx_uv = ::whiteout::models::wem::mdx_uv;

/// §5.4: the widest turn the tool leaves between two rotation keys. The game
/// goes the short way, so past half a circle it plays the other way round; a
/// third of one leaves room for a later nudge.
constexpr f32 kWidestTurn = 2.0943951023931953f;
/// §5.4: how far a set may swing off the point it was turned about between
/// two of that turn's keys, in UV: a texel of a 256 texture.
constexpr f32 kMostSwing = 1.0f / 256.0f;
constexpr u32 kSphereEnvMap = 0x2;

mdx_uv::UvValues ToMdx(const TvValues& values) {
    mdx_uv::UvValues out;
    out.translation = values.translation;
    out.angle = values.angle;
    out.scale = values.scale;
    return out;
}

TvValues FromMdx(const mdx_uv::UvValues& values) {
    TvValues out;
    out.translation = values.translation;
    out.angle = values.angle;
    out.scale = values.scale;
    return out;
}

/// @p v turned by @p radians.
Vector2f Turned(const Vector2f& v, f32 radians) {
    const f32 c = std::cos(radians);
    const f32 s = std::sin(radians);
    return Vector2f{c * v.x - s * v.y, s * v.x + c * v.y};
}

/// @p v over @p scale, axis by axis. A collapsed axis has no inverse, and
/// nothing moves along it (§5.3).
Vector2f Over(const Vector2f& v, const Vector2f& scale) {
    return Vector2f{scale.x != 0.0f ? v.x / scale.x : 0.0f, scale.y != 0.0f ? v.y / scale.y : 0.0f};
}

bool HasUvFeature(const wem::CommonMaterial& common, u32 ordinal) {
    return wem::FindFeature(common.features, wem::FeatureKind::UvAnimation, ordinal) != nullptr;
}

// ---- The layers ---------------------------------------------------------------------

std::vector<TvLayer> Layers(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot) {
    std::vector<TvLayer> out;
    if (model >= document.models.size())
        return out;
    const wem::Model& source = document.models[model];
    const wem::Material* material = wem::Resolve(source, slot, profile);
    if (!material)
        return out;
    const wem::CommonMaterial& common = material->Common();
    const auto* block = std::get_if<wem::native::MdxMaterial>(&material->Native());
    // The file the session draws: its own profile's, or the Reforged one a
    // Generic set is drawn as, whose materials number as that set's do.
    const wem::MdxLayerMap map =
        wem::MdxLayerMapOf(document, model, profile, wem::MdxFileVersion(DrawnProfile(profile)));
    if (slot >= map.layerOfOrdinal.size())
        return out;
    const std::vector<u32>& layerOf = map.layerOfOrdinal[slot];
    const u32 ordinals =
        std::min(block ? static_cast<u32>(block->layers.size()) : common.ordinalCount(), static_cast<u32>(layerOf.size()));

    const auto readsUvSet = [&](u32 ordinal) {
        if (block)
            return (static_cast<u32>(block->layers[ordinal].shadingFlags) & kSphereEnvMap) == 0;
        const wem::TextureInput* input = common.inputAt(ordinal);
        return input && input->mapping == wem::UVMappingMode::ExplicitUV;
    };
    const auto textured = [&](u32 ordinal) {
        if (block)
            return true;
        const wem::TextureInput* input = common.inputAt(ordinal);
        return input && input->hasTexture();
    };
    const auto ownState = [&](u32 ordinal) {
        if (HasUvFeature(common, ordinal))
            return true;
        const wem::TextureInput* input = block ? nullptr : common.inputAt(ordinal);
        return input && !input->uvTransform.isIdentity();
    };

    for (u32 layer = 0; layer < map.layerCount[slot]; ++layer) {
        // A drawn layer has one texture matrix, so one ordinal stands for it:
        // the one that holds its texture animation already, else its first
        // textured one (a Reforged material's base colour map), else its first.
        u32 chosen = wem::kInvalidIndex;
        u32 first = wem::kInvalidIndex;
        for (u32 ordinal = 0; ordinal < ordinals; ++ordinal) {
            if (layerOf[ordinal] != layer)
                continue;
            if (first == wem::kInvalidIndex)
                first = ordinal;
            if (HasUvFeature(common, ordinal)) {
                chosen = ordinal;
                break;
            }
        }
        for (u32 ordinal = 0; ordinal < ordinals && chosen == wem::kInvalidIndex; ++ordinal)
            if (layerOf[ordinal] == layer && textured(ordinal))
                chosen = ordinal;
        if (chosen == wem::kInvalidIndex)
            chosen = first;
        if (chosen == wem::kInvalidIndex)
            continue;
        TvLayer entry;
        entry.layer = layer;
        entry.ordinal = chosen;
        entry.refusal = readsUvSet(chosen) ? TvRefusal::None : TvRefusal::NoUvSet;
        for (u32 ordinal = 0; ordinal < ordinals; ++ordinal)
            entry.otherMap = entry.otherMap || (ordinal != chosen && layerOf[ordinal] == layer && ownState(ordinal));
        out.push_back(entry);
    }
    return out;
}

// ---- A key, by its channel's type ---------------------------------------------------

wem::geom::AttrType TrackType(TvTrack track) {
    return track == TvTrack::Rotation ? wem::geom::AttrType::Quat : wem::geom::AttrType::F32x3;
}

Vector2f Decode(TvTrack track, wem::geom::AttrType type, std::span<const u8> key) {
    if (key.size() < wem::geom::AttrTypeSize(type))
        return track == TvTrack::Scale ? Vector2f{1.0f, 1.0f} : Vector2f{0.0f, 0.0f};
    return mdx_uv::DecodeKey(TvChannel(track), type, key.data());
}

std::vector<u8> Encode(TvTrack track, wem::geom::AttrType type, const Vector2f& value) {
    return mdx_uv::EncodeKey(TvChannel(track), type, value);
}

bool Smooth(TvTrack track, wem::geom::AttrType type) {
    return mdx_uv::IsMdxSpelling(TvChannel(track), type);
}

// ---- The matrix and the solve (§1.2, §5.3) --------------------------------------------

wem::Matrix3x2f Matrix(const TvValues& values) {
    return mdx_uv::MatrixOf(ToMdx(values));
}

TvValues Fixed(const wem::Matrix3x2f& fixed) {
    const std::optional<mdx_uv::UvValues> values = mdx_uv::FixedValues(fixed);
    return values ? FromMdx(*values) : TvValues{};
}

bool Unplayable(const wem::Matrix3x2f& fixed) {
    return !fixed.isIdentity() && !mdx_uv::FixedValues(fixed).has_value();
}

Vector2f Centre() {
    return Vector2f{0.5f, 0.5f};
}

/// The set's bounds carried through the matrix. `R * S` scales along the
/// set's own axes and then turns, so the box turns with the set and its sides
/// stay its U and V: each handle is then one of the three values and no other.
TvBox Box(const TvValues& values, const Vector2f& low, const Vector2f& high) {
    TvBox box;
    box.centre = Matrix(values).apply(Vector2f{(low.x + high.x) * 0.5f, (low.y + high.y) * 0.5f});
    box.axisU = Turned(Vector2f{1.0f, 0.0f}, values.angle);
    box.axisV = Turned(Vector2f{0.0f, 1.0f}, values.angle);
    box.half = Vector2f{std::fabs(values.scale.x) * (high.x - low.x) * 0.5f,
                        std::fabs(values.scale.y) * (high.y - low.y) * 0.5f};
    return box;
}

/// `T' = T + L^-1 * delta`, with `L = R * S`: the translation is added ahead
/// of the turn and the scale, so it is in the set's own axes.
TvValues Move(const TvValues& values, const Vector2f& delta) {
    TvValues out = values;
    const Vector2f step = Over(Turned(delta, -values.angle), values.scale);
    out.translation = Vector2f{values.translation.x + step.x, values.translation.y + step.y};
    return out;
}

/// The game turns about the centre `c`; a turn about `p` is that and a
/// translation: `T' = T + L'^-1 * (R(phi) - I) * (c - p)`, which with
/// `L' = R(theta + phi) * S` is `S^-1 * (R(-theta) - R(-theta')) * (c - p)`.
TvValues Turn(const TvValues& values, f32 radians, const Vector2f& pivot) {
    TvValues out = values;
    out.angle = values.angle + radians;
    const Vector2f arm{Centre().x - pivot.x, Centre().y - pivot.y};
    const Vector2f before = Turned(arm, -values.angle);
    const Vector2f after = Turned(arm, -out.angle);
    const Vector2f step = Over(Vector2f{before.x - after.x, before.y - after.y}, values.scale);
    out.translation = Vector2f{values.translation.x + step.x, values.translation.y + step.y};
    return out;
}

/// A scale by `K` along the box, about `p`: `S' = K * S` and
/// `T' = T + L'^-1 * (R * K * R^-1 - I) * (c - p)`, which with `a = R^-1 * (c - p)`
/// is `S'^-1 * (K * a - a)`.
TvValues Scale(const TvValues& values, const Vector2f& factors, const Vector2f& pivot) {
    TvValues out = values;
    out.scale = Vector2f{values.scale.x * factors.x, values.scale.y * factors.y};
    const Vector2f arm = Turned(Vector2f{Centre().x - pivot.x, Centre().y - pivot.y}, -values.angle);
    const Vector2f step = Over(Vector2f{arm.x * factors.x - arm.x, arm.y * factors.y - arm.y}, out.scale);
    out.translation = Vector2f{values.translation.x + step.x, values.translation.y + step.y};
    return out;
}

// ---- A turn past half a circle (§5.4) -------------------------------------------------

f32 WidestTurn(wem::geom::AttrType type) {
    // The rule is the quaternion's. A track that keys its angle as a number,
    // as another game's does, plays a whole turn between two keys as one.
    return type == wem::geom::AttrType::Quat ? kWidestTurn : 0.0f;
}

u32 TurnSpans(wem::geom::AttrType type, f32 radians) {
    const f32 widest = WidestTurn(type);
    if (widest <= 0.0f)
        return 1;
    return std::max(1u, static_cast<u32>(std::ceil(std::fabs(radians) / widest - 1e-4f)));
}

/// Between two keys of a turn about `p` the angle runs evenly and so does the
/// translation, where a turn about `p` wants it on an arc: halfway the set is
/// `|c - p| * (1 - cos(span / 2))` off its place, and nowhere further.
f32 WidestTurnAbout(const Vector2f& pivot) {
    const f32 arm = std::hypot(pivot.x - Centre().x, pivot.y - Centre().y);
    if (arm <= kMostSwing)
        return 0.0f;
    return 2.0f * std::acos(1.0f - kMostSwing / arm);
}

// ---- Convert to Keys (§3.4) -----------------------------------------------------------

bool Keyed(const wem::Document& document, u32 model, const TrackRow& row) {
    const wem::AnimChannel* channel = FindChannel(document.models[model], row.target);
    return channel && KeyedAnywhere(document, model, channel->id);
}

/// A global loop of @p model that is @p milliseconds long, or `kInvalidIndex`.
u32 LoopOf(const wem::Document& document, u32 model, u32 milliseconds) {
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model == model && IsGlobalLoop(clip) && ClipMs(clip) == milliseconds)
            return c;
    }
    return wem::kInvalidIndex;
}

TvConvertEdits Convert(wem::Document& document, u32 model, const TvSubject& subject) {
    TvConvertEdits out;
    if (model >= document.models.size() || !subject.Valid() || !subject.HasFeature())
        return out;
    wem::ProfileMaterialSet* set = document.models[model].setFor(subject.profile);
    if (!set || subject.material >= set->materials.size())
        return out;
    wem::Material& material = set->materials[subject.material];
    wem::MaterialFeature* feature = nullptr;
    // `InitCommon`, as the feature was added: a block says nothing about UV
    // motion, so it does not go stale.
    for (wem::MaterialFeature& candidate : material.InitCommon().features)
        if (candidate.id == subject.feature)
            feature = &candidate;
    wem::UvAnimationFeature* uv = feature ? feature->uvAnimation() : nullptr;
    if (!uv || !uv->isConstantRate())
        return out;
    const wem::UvAnimationFeature rate = *uv;

    // The keys are the export's own (`mdx_uv`), over the standing state the
    // rate moves on from; a transform with a shear has none, and the export
    // drops such a layer's motion whole.
    const wem::TextureInput* input = material.hasNative() ? nullptr : material.Common().inputAt(subject.ordinal);
    const std::optional<mdx_uv::UvState> standing =
        mdx_uv::StandingUv(input ? input->uvTransform : wem::Matrix3x2f{});
    const TrackRow& translation = subject.rows[static_cast<usize>(TvTrack::Translation)];
    const TrackRow& rotation = subject.rows[static_cast<usize>(TvTrack::Rotation)];
    // A track the document keys already has replaced its rate: the export
    // writes the keys, so there is nothing of the rate to keep.
    const mdx_uv::ScrollKeys scroll =
        standing ? mdx_uv::ScrollKeysOf(*standing, rate.scrollRate) : mdx_uv::ScrollKeys{};
    const bool writeScroll = scroll.milliseconds > 0 && !Keyed(document, model, translation);
    const bool writeTurn = standing && rate.rotateRate != 0.0f && !Keyed(document, model, rotation);
    // The turn shares the scroll's period, and takes one whole turn's when
    // nothing scrolls.
    const u32 period = writeScroll ? scroll.milliseconds : writeTurn ? mdx_uv::TurnPeriod(rate.rotateRate) : 0;

    if (period != 0) {
        u32 loop = LoopOf(document, model, period);
        if (loop == wem::kInvalidIndex) {
            NewClip made;
            made.name = (subject.slot < document.models[model].materialSlots.size()
                             ? document.models[model].materialSlots[subject.slot]
                             : std::string("Material")) +
                        " texture animation";
            made.duration = static_cast<f32>(period) / 1000.0f;
            made.globalLoop = true;
            out.loop = AddClip(document, model, made);
            loop = static_cast<u32>(document.clips.size() - 1);
        }
        const AnimCapture capture = CaptureClips(document, model, {loop});
        if (writeScroll) {
            const std::vector<u8> start = Encode(TvTrack::Translation, translation.type, Vector2f{scroll.start.x, scroll.start.y});
            const std::vector<u8> end = Encode(TvTrack::Translation, translation.type, Vector2f{scroll.end.x, scroll.end.y});
            WriteTrackKey(document, model, loop, translation.target, translation.type, 0, start, start);
            WriteTrackKey(document, model, loop, translation.target, translation.type, scroll.milliseconds, end, start);
        }
        if (writeTurn) {
            const mdx_uv::TurnKeys keys = mdx_uv::TurnKeysOf(rate.rotateRate, standing->angle, period);
            const std::vector<u8> first = Encode(TvTrack::Rotation, rotation.type, Vector2f{keys.angles[0], 0.0f});
            for (usize k = 0; k < keys.times.size(); ++k)
                WriteTrackKey(document, model, loop, rotation.target, rotation.type, keys.times[k],
                              Encode(TvTrack::Rotation, rotation.type, Vector2f{keys.angles[k], 0.0f}), first);
        }
        out.keys = DiffClips(document, model, capture);
    }

    MaterialCapture before = CaptureMaterial(document, model, subject.profile, subject.material);
    // A scale rate has no period and no form in the file; it goes with the rest.
    *uv = wem::UvAnimationFeature{};
    out.material = MakeMaterialValueEdit(document, model, std::move(before));
    return out;
}

constexpr TvGame kWarcraft{
    .layers = Layers,
    .trackType = TrackType,
    .decode = Decode,
    .encode = Encode,
    .smooth = Smooth,
    .matrix = Matrix,
    .fixed = Fixed,
    .unplayable = Unplayable,
    .centre = Centre,
    .box = Box,
    .move = Move,
    .turn = Turn,
    .scale = Scale,
    .turnSpans = TurnSpans,
    .widestTurn = WidestTurn,
    .widestTurnAbout = WidestTurnAbout,
    .convert = Convert,
};

} // namespace

const TvGame* TvGameOf(wem::ProfileId profile) {
    // A Generic set is drawn as its Reforged derive (`DrawnProfile`), so it is
    // Warcraft III's file that plays it.
    switch (profile) {
    case wem::ProfileId::Wc3Classic:
    case wem::ProfileId::Wc3Reforged:
    case wem::ProfileId::Wc3Definitive:
    case wem::ProfileId::Generic:
        return &kWarcraft;
    case wem::ProfileId::Sc2:
    case wem::ProfileId::Heroes:
        return StarCraftTvGame();
    default:
        return nullptr;
    }
}

} // namespace whiteout::flakes::edit

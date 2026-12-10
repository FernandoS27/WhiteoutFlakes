// StarCraft II's and Heroes' part of the TVAnim Editor (EDIT_MODE_SC2_PROFILE_PLAN.md
// S4.11): a `MAT_` layer composes `uv' = S * R * (uv - (c + offset)) + c`
// about the texture's centre, keys its three values as plain numbers on
// Linear tracks, and has no constant rate. The arithmetic is WhiteoutLib's
// (`wem/anim/m3_uv.h`), which the `.m3` import and export call too.

#include "edit/tvanim.h"
#include "edit/tvanim_edits.h"

#include <whiteout/models/wem/anim/m3_uv.h>
#include <whiteout/models/wem/native/m3_native.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whiteout::flakes::edit {

namespace {

namespace m3_uv = ::whiteout::models::wem::m3_uv;

/// §5.4's swing bound, as Warcraft III's arm keeps it: a texel of a 256 texture.
constexpr f32 kMostSwing = 1.0f / 256.0f;

m3_uv::UvValues ToM3(const TvValues& values) {
    m3_uv::UvValues out;
    out.offset = values.translation;
    out.angle = values.angle;
    out.tiling = values.scale;
    return out;
}

TvValues FromM3(const m3_uv::UvValues& values) {
    TvValues out;
    out.translation = values.offset;
    out.angle = values.angle;
    out.scale = values.tiling;
    return out;
}

Vector2f Turned(const Vector2f& v, f32 radians) {
    const f32 c = std::cos(radians);
    const f32 s = std::sin(radians);
    return Vector2f{c * v.x - s * v.y, s * v.x + c * v.y};
}

Vector2f Over(const Vector2f& v, const Vector2f& scale) {
    return Vector2f{scale.x != 0.0f ? v.x / scale.x : 0.0f, scale.y != 0.0f ? v.y / scale.y : 0.0f};
}

/// `(S * R)^-1 * v`: a canvas step as the offset reads it.
Vector2f Unmapped(const TvValues& values, const Vector2f& v) {
    return Turned(Over(v, values.scale), -values.angle);
}

// ---- The layers ---------------------------------------------------------------------

/// Each ordinal is one `MAT_` layer with a transform of its own, so every one
/// stands for itself. A composite's sections are materials of their own slots.
std::vector<TvLayer> Layers(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot) {
    std::vector<TvLayer> out;
    if (model >= document.models.size())
        return out;
    const wem::Material* material = wem::Resolve(document.models[model], slot, profile);
    if (!material)
        return out;
    if (const auto* block = std::get_if<wem::native::M3Material>(&material->Native());
        block && !std::holds_alternative<wem::native::M3Standard>(block->body))
        return out;
    const wem::CommonMaterial& common = material->Common();
    for (u32 ordinal = 0; ordinal < common.ordinalCount(); ++ordinal) {
        const wem::TextureInput* input = common.inputAt(ordinal);
        TvLayer entry;
        entry.layer = ordinal;
        entry.ordinal = ordinal;
        entry.refusal = input && input->mapping == wem::UVMappingMode::ExplicitUV ? TvRefusal::None
                                                                                  : TvRefusal::NoUvSet;
        out.push_back(entry);
    }
    return out;
}

// ---- A key, by its channel's type ---------------------------------------------------

/// `uvOffset` and `uvTiling` key two numbers, `uvAngle` three of which z turns.
wem::geom::AttrType TrackType(TvTrack track) {
    return track == TvTrack::Rotation ? wem::geom::AttrType::F32x3 : wem::geom::AttrType::F32x2;
}

/// Another game's spelling (a Warcraft III layer brought in) reads as its
/// numbers: x and y, and a quaternion as its turn about z.
Vector2f Decode(TvTrack track, wem::geom::AttrType type, std::span<const u8> key) {
    const Vector2f rest = track == TvTrack::Scale ? Vector2f{1.0f, 1.0f} : Vector2f{0.0f, 0.0f};
    if (key.size() < wem::geom::AttrTypeSize(type))
        return rest;
    f32 v[4] = {};
    std::memcpy(v, key.data(), std::min<usize>(key.size(), sizeof(v)));
    if (track == TvTrack::Rotation) {
        switch (type) {
        case wem::geom::AttrType::F32:
            return Vector2f{v[0], 0.0f};
        case wem::geom::AttrType::F32x3:
            return Vector2f{v[2], 0.0f};
        case wem::geom::AttrType::Quat:
            return Vector2f{2.0f * std::atan2(v[2], v[3]), 0.0f};
        default:
            return rest;
        }
    }
    return type == wem::geom::AttrType::F32x2 || type == wem::geom::AttrType::F32x3 ? Vector2f{v[0], v[1]} : rest;
}

std::vector<u8> Encode(TvTrack track, wem::geom::AttrType type, const Vector2f& value) {
    std::vector<u8> bytes(wem::geom::AttrTypeSize(type), 0);
    const auto put = [&](std::initializer_list<f32> values) {
        usize at = 0;
        for (const f32 v : values) {
            if (at + sizeof(f32) > bytes.size())
                break;
            std::memcpy(bytes.data() + at, &v, sizeof(f32));
            at += sizeof(f32);
        }
    };
    if (track == TvTrack::Rotation) {
        const f32 half = value.x * 0.5f;
        switch (type) {
        case wem::geom::AttrType::F32:
            put({value.x});
            break;
        case wem::geom::AttrType::F32x3:
            put({0.0f, 0.0f, value.x});
            break;
        case wem::geom::AttrType::Quat:
            put({0.0f, 0.0f, std::sin(half), std::cos(half)});
            break;
        default:
            break;
        }
        return bytes;
    }
    const f32 z = track == TvTrack::Scale ? 1.0f : 0.0f;
    put({value.x, value.y, z});
    return bytes;
}

/// `uvAngle` takes tangents as any curve does, which the `.m3` export bakes to
/// the lines the game plays (SC2_CURVE_LIFT_DESIGN.md §3.4); the two numbers
/// of `uvOffset` and `uvTiling` take none.
bool Smooth(TvTrack, wem::geom::AttrType type) {
    return type != wem::geom::AttrType::F32x2;
}

// ---- The matrix and the solve (§1.2, §5.3) --------------------------------------------

wem::Matrix3x2f Matrix(const TvValues& values) {
    return m3_uv::MatrixOf(ToM3(values));
}

TvValues Fixed(const wem::Matrix3x2f& fixed) {
    return FromM3(m3_uv::ValuesOf(fixed));
}

/// A shear has no `S * R` form.
bool Unplayable(const wem::Matrix3x2f& fixed) {
    const wem::Matrix3x2f back = Matrix(Fixed(fixed));
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 3; ++c)
            if (std::fabs(back.m[r][c] - fixed.m[r][c]) > 1e-4f)
                return true;
    return false;
}

Vector2f Centre() {
    return Vector2f{0.5f, 0.5f};
}

/// The set's bounds carried through the matrix, boxed along the canvas: the
/// game scales after it turns, so a handle along U or V is one tiling and no
/// other, which a box turned with the set could not say.
TvBox Box(const TvValues& values, const Vector2f& low, const Vector2f& high) {
    const wem::Matrix3x2f matrix = Matrix(values);
    Vector2f lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
    for (const Vector2f& corner : {low, Vector2f{high.x, low.y}, high, Vector2f{low.x, high.y}}) {
        const Vector2f at = matrix.apply(corner);
        lo = Vector2f{std::min(lo.x, at.x), std::min(lo.y, at.y)};
        hi = Vector2f{std::max(hi.x, at.x), std::max(hi.y, at.y)};
    }
    TvBox box;
    box.centre = Vector2f{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f};
    box.half = Vector2f{(hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f};
    return box;
}

/// `o' = o - (S * R)^-1 * delta`: the offset is taken off ahead of the turn.
TvValues Move(const TvValues& values, const Vector2f& delta) {
    TvValues out = values;
    const Vector2f step = Unmapped(values, delta);
    out.translation = Vector2f{values.translation.x - step.x, values.translation.y - step.y};
    return out;
}

/// The game turns about `c`; held at `p`, the set's point there stays put:
/// `o' = o + (S * R)^-1 * (p - c) - (S * R')^-1 * (p - c)`.
TvValues Turn(const TvValues& values, f32 radians, const Vector2f& pivot) {
    TvValues out = values;
    out.angle = values.angle + radians;
    const Vector2f arm{pivot.x - Centre().x, pivot.y - Centre().y};
    const Vector2f before = Unmapped(values, arm);
    const Vector2f after = Unmapped(out, arm);
    out.translation = Vector2f{values.translation.x + before.x - after.x, values.translation.y + before.y - after.y};
    return out;
}

/// The same with `S' = K * S` along the canvas.
TvValues Scale(const TvValues& values, const Vector2f& factors, const Vector2f& pivot) {
    TvValues out = values;
    out.scale = Vector2f{values.scale.x * factors.x, values.scale.y * factors.y};
    const Vector2f arm{pivot.x - Centre().x, pivot.y - Centre().y};
    const Vector2f before = Unmapped(values, arm);
    const Vector2f after = Unmapped(out, arm);
    out.translation = Vector2f{values.translation.x + before.x - after.x, values.translation.y + before.y - after.y};
    return out;
}

// ---- A turn between two keys (§5.4) -------------------------------------------------

/// The angle is a number, run evenly between keys: any turn plays as keyed.
f32 WidestTurn(wem::geom::AttrType) {
    return 0.0f;
}

u32 TurnSpans(wem::geom::AttrType, f32) {
    return 1;
}

/// Between two keys of a turn about `p` the angle and the offset both run
/// evenly, where a turn about `p` wants an arc: the set swings off `p` as
/// Warcraft III's does.
f32 WidestTurnAbout(const Vector2f& pivot) {
    const f32 arm = std::hypot(pivot.x - Centre().x, pivot.y - Centre().y);
    if (arm <= kMostSwing)
        return 0.0f;
    return 2.0f * std::acos(1.0f - kMostSwing / arm);
}

/// No `MAT_` field states a rate, and the `.m3` export writes none.
TvConvertEdits Convert(wem::Document&, u32, const TvSubject&) {
    return {};
}

constexpr TvGame kStarCraft{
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

const TvGame* StarCraftTvGame() {
    return &kStarCraft;
}

} // namespace whiteout::flakes::edit

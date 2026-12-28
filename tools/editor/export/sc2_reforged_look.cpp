// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "sc2_reforged_look.h"

#include "color_math.h"
#include "pbr_surface.h"
#include "texture_rows.h"

#include "renderer/assets/env_cube_texture.h"
#include "renderer/core/sc2_display.h"
#include "renderer/core/tonemap_math.h"
#include "renderer/ibl/split_sum.h"
#include "renderer/profiles/sc2_heroes/sc2_light_rig.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <random>
#include <span>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace core = renderer::core;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;
using tx::pbr::ColorInput;
using tx::pbr::DecalOp;
using tx::pbr::ScalarInput;

constexpr f32 kPi = std::numbers::pi_v<f32>;

Vector3f Grey(f32 v) {
    return {v, v, v};
}
template <typename Fn>
Vector3f Each(const Vector3f& a, Fn&& fn) {
    return {fn(a.x), fn(a.y), fn(a.z)};
}
f32 Saturate(f32 v) {
    return std::clamp(v, 0.0f, 1.0f);
}
Vector3f Saturate(const Vector3f& a) {
    return Each(a, [](f32 v) { return Saturate(v); });
}
Vector3f AtLeast(const Vector3f& a, f32 floor) {
    return Each(a, [&](f32 v) { return std::max(v, floor); });
}
f32 Smoothstep(f32 t) {
    t = Saturate(t);
    return t * t * (3.0f - 2.0f * t);
}

/// The matrix that gives a colour's dot products with @p r, @p g and @p b.
/// transform_normal takes the colour as a row, so they are its columns.
Matrix44f ColorMatrix(const Vector3f& r, const Vector3f& g, const Vector3f& b) {
    Matrix44f m = Matrix44f::identity();
    for (std::size_t i = 0; i < 3; ++i) {
        m.data[i][0] = r.data[i];
        m.data[i][1] = g.data[i];
        m.data[i][2] = b.data[i];
    }
    return m;
}

/// The sRGB transfer both ways off tables: the solver takes it some tens of
/// millions of times.
class Transfer {
public:
    Transfer() {
        for (std::size_t i = 0; i <= kSteps; ++i) {
            const f32 v = static_cast<f32>(i) / static_cast<f32>(kSteps);
            encode_[i] = color::LinearToSrgb(v);
            decode_[i] = color::SrgbToLinear(v);
        }
        encode_[kSteps + 1] = encode_[kSteps];
        decode_[kSteps + 1] = decode_[kSteps];
    }
    f32 Encode(f32 linear) const {
        return Read(encode_, linear);
    }
    f32 Decode(f32 display) const {
        return Read(decode_, display);
    }

private:
    static constexpr std::size_t kSteps = 4096;
    using Table = std::array<f32, kSteps + 2>;
    static f32 Read(const Table& table, f32 v) {
        const f32 at = Saturate(v) * static_cast<f32>(kSteps);
        const std::size_t i = static_cast<std::size_t>(at);
        return table[i] + (table[i + 1] - table[i]) * (at - static_cast<f32>(i));
    }
    Table encode_, decode_;
};

const Transfer& Srgb() {
    static const Transfer transfer;
    return transfer;
}
Vector3f Encode(const Transfer& t, const Vector3f& linear) {
    return Each(linear, [&](f32 v) { return t.Encode(v); });
}
Vector3f Decode(const Transfer& t, const Vector3f& display) {
    return Each(display, [&](f32 v) { return t.Decode(v); });
}

// ----------------------------------------------------------------------------
// How far two colours are apart
// ----------------------------------------------------------------------------

const Matrix44f kLinearToLms = ColorMatrix({0.4122214708f, 0.5363325363f, 0.0514459929f},
                                           {0.2119034982f, 0.6806995451f, 0.1073969566f},
                                           {0.0883024619f, 0.2817188376f, 0.6299787005f});
const Matrix44f kLmsToOkLab = ColorMatrix({0.2104542553f, 0.7936177850f, -0.0040720468f},
                                          {1.9779984951f, -2.4285922050f, 0.4505937099f},
                                          {0.0259040371f, 0.7827717662f, -0.8086757660f});

/// OKLab of a linear colour, in steps of a hundred: what a hue is judged in,
/// where CIELAB takes a violet for a paler blue.
Vector3f OkLab(const Vector3f& linear) {
    const Vector3f lms = Each(transform_normal(linear, kLinearToLms),
                              [](f32 v) { return std::cbrt(std::max(v, 1e-9f)); });
    return transform_normal(lms, kLmsToOkLab) * 100.0f;
}

// ----------------------------------------------------------------------------
// The team colours a painted surface is judged under
// ----------------------------------------------------------------------------

constexpr std::size_t kTeams = 4;
constexpr std::array<Vector3f, kTeams> kTeamColors = {
    {{0.0f, 66.0f / 255.0f, 1.0f},
     {1.0f, 3.0f / 255.0f, 3.0f / 255.0f},
     {1.0f, 252.0f / 255.0f, 1.0f / 255.0f},
     {28.0f / 255.0f, 167.0f / 255.0f, 134.0f / 255.0f}}};

/// The team colour as Reforged's shader multiplies it: decoded.
const std::array<Vector3f, kTeams>& LinearTeams() {
    static const std::array<Vector3f, kTeams> linear = [] {
        std::array<Vector3f, kTeams> out;
        for (std::size_t t = 0; t < kTeams; ++t)
            out[t] = Each(kTeamColors[t], color::SrgbToLinear);
        return out;
    }();
    return linear;
}

// ----------------------------------------------------------------------------
// The ball both games light
// ----------------------------------------------------------------------------

/// A normal, and the direction from there to the eye.
struct ViewPoint {
    Vector3f normal{}, eye{};
};

constexpr std::size_t kNormals = 18;
constexpr std::size_t kTurns = 16;
constexpr std::array<f32, 3> kPitches = {0.25f, 0.7f, 0.98f}; ///< Of the eye, in radians.

/// Normals spread over what an eye sees of a ball, from three heights, each
/// with its eye at every step of a turn under the light.
std::vector<ViewPoint> Ball() {
    constexpr std::size_t kPerPitch = kNormals / kPitches.size();
    std::vector<ViewPoint> points;
    points.reserve(kNormals * kTurns);
    for (const f32 pitch : kPitches) {
        const Vector3f eye{std::cos(pitch), 0.0f, std::sin(pitch)};
        const Vector3f right{0.0f, 1.0f, 0.0f};
        const Vector3f up = cross(eye, right);
        for (std::size_t i = 0; i < kPerPitch; ++i) {
            const f32 out =
                std::sqrt((static_cast<f32>(i) + 0.5f) / static_cast<f32>(kPerPitch)) * 0.985f;
            const f32 around = static_cast<f32>(i) * 2.39996f + pitch * 3.0f;
            const Vector3f normal = right * (out * std::cos(around)) +
                                    up * (out * std::sin(around)) +
                                    eye * std::sqrt(1.0f - out * out);
            for (std::size_t t = 0; t < kTurns; ++t) {
                const Matrix44f turn = Matrix44f::rotation_z(2.0f * kPi * static_cast<f32>(t) /
                                                             static_cast<f32>(kTurns));
                points.push_back({transform_normal(normal, turn), transform_normal(eye, turn)});
            }
        }
    }
    return points;
}

/// How far off a highlight's middle it is read, in degrees, and what each counts.
constexpr std::array<f32, 6> kOffPeak = {0.0f, 4.0f, 8.0f, 13.0f, 20.0f, 30.0f};
constexpr std::array<f32, 6> kOffPeakWeight = {1.0f / 4.8f, 1.0f / 4.8f, 1.0f / 4.8f,
                                               0.8f / 4.8f, 0.6f / 4.8f, 0.4f / 4.8f};

/// Normals at each of @ref kOffPeak off the mirror direction of @p light, for
/// eyes all around: the angles outer, the eyes inner.
std::vector<ViewPoint> AroundHighlight(const Vector3f& light) {
    constexpr int kEyes = 6;
    struct Eye {
        Vector3f eye{}, half{}, aside{};
    };
    std::vector<Eye> eyes;
    for (const f32 pitch : kPitches) {
        for (int t = 0; t < kEyes; ++t) {
            const Vector3f eye =
                transform_normal({std::cos(pitch), 0.0f, std::sin(pitch)},
                                 Matrix44f::rotation_z(2.0f * kPi * (static_cast<f32>(t) + 0.5f) /
                                                       static_cast<f32>(kEyes)));
            if (eye.dot(light) < -0.6f)
                continue; // the highlight would lie on the far side
            const Vector3f half = (light + eye).normalized();
            const Vector3f u = cross(half, Vector3f{0.01f, 0.01f, 1.01f}).normalized();
            const f32 around = static_cast<f32>(t) * 2.4f + pitch;
            eyes.push_back({eye, half, u * std::cos(around) + cross(half, u) * std::sin(around)});
        }
    }
    std::vector<ViewPoint> points;
    points.reserve(eyes.size() * kOffPeak.size());
    for (const f32 degrees : kOffPeak) {
        const f32 off = degrees * kPi / 180.0f;
        for (const Eye& at : eyes)
            points.push_back({at.half * std::cos(off) + at.aside * std::sin(off), at.eye});
    }
    return points;
}

// ----------------------------------------------------------------------------
// StarCraft II's light (m3_standard.slang, sc2_tonemap.slang)
// ----------------------------------------------------------------------------

class SourceLight {
public:
    explicit SourceLight(bool heroes)
        : rig_(renderer::profiles::sc2_heroes::FallbackRig(false, heroes)), grade_(rig_.grade),
          key_((rig_.keyDir * -1.0f).normalized()), fill_((rig_.fillDir * -1.0f).normalized()),
          back_((rig_.backDir * -1.0f).normalized()) {
        const f32 diffuse = rig_.hdrDiffuseMul;
        keyColor_ = rig_.keyColor * (rig_.keyMul * diffuse);
        fillColor_ = rig_.fillColor * (rig_.fillMul * diffuse);
        backColor_ = rig_.backColor * (rig_.backMul * diffuse);
        ambient_ = rig_.ambient * rig_.hdrAmbientMul;
        keySpecular_ = rig_.keySpecColor * (rig_.keySpecMul * rig_.hdrSpecMul);
    }

    const Vector3f& Key() const {
        return key_;
    }

    /// What reaches @p at: over the whole surface, and the highlight's place.
    struct Received {
        Vector3f diffuse{};
        f32 halfway = 0.0f; ///< N.H; 0 where the key is behind the surface.
    };
    Received At(const ViewPoint& at, bool doubleLambert) const {
        const auto facing = [&](const Vector3f& light) {
            const f32 d = at.normal.dot(light);
            return doubleLambert ? 2.0f * d - 1.0f : d;
        };
        const f32 key = facing(key_);
        Received out;
        out.diffuse = keyColor_ * Saturate(key) + ambient_ + fillColor_ * Saturate(facing(fill_)) +
                      backColor_ * Saturate(facing(back_));
        if (key > 0.0f)
            out.halfway = std::max(at.normal.dot((key_ + at.eye).normalized()), 1e-6f);
        return out;
    }
    Vector3f Highlight(const Received& at, const Vector3f& specular, f32 exponent) const {
        if (at.halfway <= 0.0f)
            return {};
        return specular * keySpecular_ * std::min(std::pow(at.halfway, exponent), 1.0f);
    }

    /// Scene light as the screen shows it: past 1.5 it turns grey, then the
    /// curve on the luminance and the light's colour grading.
    Vector3f Tone(Vector3f scene) const {
        const f32 level =
            std::max(scene.dot({core::kSc2LumR, core::kSc2LumG, core::kSc2LumB}), 1e-6f);
        if (rig_.tonemapOperator != 0)
            scene += (Grey(level) - scene) * Saturate((level - core::kSc2WhiteShift) / level);
        const f32 shown = core::Sc2Tonemap(level, rig_.tonemapOperator, rig_.exposure,
                                           rig_.whitePoint, rig_.grade.contrast);
        const Vector3f c = Saturate(scene * (shown / level));
        const f32 in[3] = {c.x, c.y, c.z};
        f32 out[3];
        grade_.Apply(in, out);
        return {out[0], out[1], out[2]};
    }

private:
    const renderer::profiles::sc2_heroes::Sc2LightRig& rig_;
    core::Sc2GradeTable grade_;
    Vector3f key_{}, fill_{}, back_{};
    Vector3f keyColor_{}, fillColor_{}, backColor_{}, ambient_{}, keySpecular_{};
};

// ----------------------------------------------------------------------------
// Reforged's light (the HD pixel shader, under the viewer's noon)
// ----------------------------------------------------------------------------

constexpr f32 kNoonShadow = 0.35f;    ///< What of the ambient a surface turned away keeps.
constexpr f32 kNoonOcclusion = 0.95f; ///< What the screen's own occlusion leaves, on average.
constexpr f32 kNormalSpread = 0.03f;  ///< The normal map's variance, which widens every lobe.
const Vector3f kNoonColor = Vector3f{0.839f, 0.839f, 0.98f} * 0.92f;
const Vector3f kNoonLight = Vector3f{1.0f, 0.35f, 1.3f}.normalized();

/// The frame's colour matrix, and its inverse.
const Matrix44f kNoonGrade =
    ColorMatrix({1.07f, -0.06f, -0.01f}, {-0.03f, 1.04f, -0.01f}, {-0.03f, -0.06f, 1.09f});
const Matrix44f kNoonUngrade = Matrix44f::inverse(kNoonGrade);

// The day probe Reforged's surfaces reflect, measured: spherical harmonics of
// the second order, in linear light, of the level a diffuse surface reads and
// of four of its ten levels of blur. In the units the finished picture is
// judged by they cannot be told from the probe.
using Harmonics = std::array<Vector3f, 9>;
constexpr Harmonics kDayIrradiance = {{{1.35791f, 1.35334f, 1.45072f},
                                       {-0.07082f, -0.06934f, -0.06242f},
                                       {0.98533f, 0.98578f, 0.98427f},
                                       {0.06033f, 0.06011f, 0.05860f},
                                       {0.00681f, 0.00686f, 0.00601f},
                                       {-0.03873f, -0.03951f, -0.03496f},
                                       {0.05374f, 0.05454f, -0.02425f},
                                       {-0.01439f, -0.01367f, -0.02750f},
                                       {-0.00163f, -0.00217f, -0.00789f}}};
constexpr f32 kDayLevels = 10.0f;
constexpr std::array<f32, 4> kDayBlur = {3.0f, 6.0f, 8.0f,
                                         9.0f}; ///< Sharper than the first reads it.
constexpr std::array<Harmonics, 4> kDayRadiance = {{{{{1.32886f, 1.33043f, 1.42691f},
                                                      {-0.06414f, -0.06362f, -0.05770f},
                                                      {0.93991f, 0.94070f, 0.93656f},
                                                      {0.05440f, 0.05499f, 0.05184f},
                                                      {0.00660f, 0.00652f, 0.00600f},
                                                      {-0.02676f, -0.02680f, -0.02329f},
                                                      {0.09004f, 0.08867f, 0.02695f},
                                                      {0.00349f, 0.00433f, -0.00170f},
                                                      {0.00393f, 0.00316f, -0.00231f}}},
                                                    {{{1.23410f, 1.23693f, 1.33594f},
                                                      {-0.04998f, -0.04994f, -0.04415f},
                                                      {0.79883f, 0.80109f, 0.81194f},
                                                      {0.04406f, 0.04744f, 0.05523f},
                                                      {0.00574f, -0.00053f, 0.00433f},
                                                      {-0.02186f, -0.02194f, -0.02181f},
                                                      {0.07484f, 0.07453f, 0.04046f},
                                                      {0.00201f, 0.00501f, 0.00495f},
                                                      {0.00761f, 0.00310f, -0.00172f}}},
                                                    {{{1.21091f, 1.20117f, 1.29637f},
                                                      {-0.03618f, -0.03014f, -0.02798f},
                                                      {0.66677f, 0.66981f, 0.67833f},
                                                      {0.04285f, 0.02676f, 0.02520f},
                                                      {-0.00055f, -0.00038f, -0.00058f},
                                                      {-0.01070f, -0.01152f, -0.00351f},
                                                      {0.03523f, 0.05079f, 0.03055f},
                                                      {0.00513f, 0.00342f, -0.00873f},
                                                      {-0.00395f, 0.00386f, 0.00321f}}},
                                                    {{{1.18798f, 1.18885f, 1.29136f},
                                                      {-0.03090f, -0.03090f, -0.02455f},
                                                      {0.56425f, 0.56299f, 0.57230f},
                                                      {0.03090f, 0.03090f, 0.03300f},
                                                      {0.0f, 0.0f, 0.0f},
                                                      {0.0f, 0.0f, 0.0f},
                                                      {0.09134f, 0.09242f, 0.06544f},
                                                      {0.0f, 0.0f, 0.0f},
                                                      {0.0f, 0.0f, 0.00629f}}}}};

Vector3f Evaluate(const Harmonics& h, const Vector3f& d) {
    return h[0] * 0.282095f + h[1] * (0.488603f * d.y) + h[2] * (0.488603f * d.z) +
           h[3] * (0.488603f * d.x) + h[4] * (1.092548f * d.x * d.y) +
           h[5] * (1.092548f * d.y * d.z) + h[6] * (0.315392f * (3.0f * d.z * d.z - 1.0f)) +
           h[7] * (1.092548f * d.x * d.z) + h[8] * (0.546274f * (d.x * d.x - d.y * d.y));
}

/// The split-sum terms Reforged scales and lifts its F0 by.
class SplitSum {
public:
    SplitSum() : table_(Generated(), 0, false) {}
    void Read(f32 facing, f32 roughness, f32& scale, f32& bias) const {
        const Vector4f terms =
            table_.At({facing, roughness}, wem::WrapMode::Clamp, wem::WrapMode::Clamp);
        scale = terms.z; // stored blue, green, red
        bias = terms.y;
    }

private:
    static std::shared_ptr<const tx::Texture> Generated() {
        constexpr i32 kSize = renderer::ibl::kSplitSumSize;
        std::vector<u8> texels;
        renderer::ibl::GenerateSplitSumLut(kSize, renderer::ibl::kSplitSumSamples, texels);
        auto table = std::make_shared<tx::Texture>(tx::Texture::create2D(
            tx::PixelFormat::RGBA8, static_cast<u32>(kSize), static_cast<u32>(kSize), 1));
        std::copy_n(texels.begin(), table->mipData(0).size(), table->mipData(0).begin());
        return table;
    }
    PbrImage table_;
};

/// A set of points as Reforged lights them, but for the material.
class TargetLight {
public:
    TargetLight(const std::vector<ViewPoint>& points, f32 rim) {
        const Vector3f axis = Vector3f{kNoonLight.x, kNoonLight.z, -kNoonLight.y}.normalized();
        const Vector3f side = cross(Vector3f{0.0f, 1.0f, 0.0f}, axis).normalized();
        const Matrix44f toProbe = ColorMatrix(side, cross(axis, side).normalized(), axis);
        const auto probed = [&](const Vector3f& v) {
            return transform_normal({v.x, v.z, -v.y}, toProbe);
        };

        const f32 top = color::Peak(kNoonColor);
        const f32 light = top + 1.0f;
        const f32 shade = kNoonShadow * light;
        points_.reserve(points.size());
        for (const ViewPoint& at : points) {
            Point p;
            const Vector3f half = (at.eye + kNoonLight).normalized();
            p.halfway = at.normal.dot(half);
            p.lit = at.normal.dot(kNoonLight);
            p.facing = at.normal.dot(at.eye);
            p.grazing = std::pow(1.0f - half.dot(at.eye), 5.0f);
            const Vector3f bounced = probed((at.normal * (2.0f * p.facing) - at.eye).normalized());
            for (std::size_t level = 0; level < kDayBlur.size(); ++level)
                p.radiance[level] = Evaluate(kDayRadiance[level], bounced);

            const Vector3f around = AtLeast(Evaluate(kDayIrradiance, probed(at.normal)), 0.0f);
            const f32 most = color::Peak(around);
            const Vector3f hue = around * (1.0f / (most + 1e-6f));
            const Vector3f toSun = kNoonColor * (1.0f / top) - hue;
            const Vector3f open = (toSun * 0.675f + hue) * (most * light);
            const Vector3f shaded = (toSun * 0.325f + hue) * (most * shade);
            const f32 away = 1.0f - Saturate(p.facing);
            p.kept = 1.0f - rim * away * away;
            p.diffuse =
                ((open - shaded) * std::max(p.lit, 0.0f) + shaded) * (kNoonOcclusion * p.kept);
            points_.push_back(p);
        }
    }

    std::size_t Size() const {
        return points_.size();
    }

    /// The highlight and the reflection at one point: per unit of F0, and with none.
    struct Lobe {
        Vector3f metal{}, bare{};
    };
    void LobesAt(f32 roughness, std::vector<Lobe>& out) const {
        static const SplitSum splitSum;
        const f32 top = color::Peak(kNoonColor);
        const f32 light = top + 1.0f;
        const f32 shade = kNoonShadow * light;
        const f32 wide = std::max(roughness, 0.1f) * 0.9f + 0.05f;
        const f32 ro = std::sqrt(std::min(wide * wide + kNormalSpread, 1.0f));
        const f32 a2 = ro * ro * ro * ro;
        const f32 k = (1.0f + ro) * (1.0f + ro) / 8.0f;
        const f32 blur = std::clamp(ro * kDayLevels, 0.0f, kDayBlur.back());
        std::size_t level = 0;
        while (level + 2 < kDayBlur.size() && blur > kDayBlur[level + 1])
            ++level;
        const f32 between =
            Saturate((blur - kDayBlur[level]) / (kDayBlur[level + 1] - kDayBlur[level]));

        out.resize(points_.size());
        for (std::size_t i = 0; i < points_.size(); ++i) {
            const Point& p = points_[i];
            const f32 spread =
                std::max(p.halfway * p.halfway * a2 + 1.0f - p.halfway * p.halfway, 1e-7f);
            const f32 ggx = a2 / (kPi * spread * spread);
            const f32 hidden = 4.0f * (p.lit * (1.0f - k) + k) * (p.facing * (1.0f - k) + k);
            const f32 visible = hidden > 0.0f ? std::min(1.0f / hidden, 1.0f) : 0.0f;
            const Vector3f direct = kNoonColor * (ggx * visible * light * std::max(p.lit, 0.0f));
            f32 scale = 0.0f, bias = 0.0f;
            splitSum.Read(Saturate(p.facing), ro, scale, bias);
            const Vector3f seen =
                AtLeast(p.radiance[level] + (p.radiance[level + 1] - p.radiance[level]) * between,
                        0.0f) *
                (kPi * kNoonOcclusion * p.kept);
            out[i].metal = (direct * (1.0f - p.grazing) + Grey(scale * shade)) * seen;
            out[i].bare = (direct * p.grazing + Grey(bias * shade)) * seen;
        }
    }

    /// Point @p i of @p albedo at @p metal, on the screen. Without a @p lobe,
    /// the surface under its highlight.
    Vector3f Shown(const Transfer& t, std::size_t i, const Lobe* lobe, const Vector3f& albedo,
                   f32 metal) const {
        Vector3f light = albedo * points_[i].diffuse * (1.0f - metal);
        if (lobe != nullptr)
            light += albedo * lobe->metal * metal + lobe->bare;
        return Encode(t, transform_normal(light, kNoonGrade));
    }

private:
    struct Point {
        f32 halfway = 0.0f, lit = 0.0f, facing = 0.0f, grazing = 0.0f;
        f32 kept = 1.0f;    ///< Of the light, past the layer's rim.
        Vector3f diffuse{}; ///< What an albedo of one gives back.
        std::array<Vector3f, kDayBlur.size()> radiance;
    };
    std::vector<Point> points_;
};

/// The HD shader's team paint: the hue mixed by the mask's root, the brightness
/// by its square.
Vector3f TeamBlend(const Vector3f& base, f32 mask, const Vector3f& team) {
    const f32 teamPeak = color::Peak(team), basePeak = color::Peak(base);
    const Vector3f baseHue = base * (1.0f / (basePeak + 1e-6f));
    const Vector3f teamHue = team * (1.0f / (teamPeak + 1e-6f));
    const Vector3f hue = (teamHue - baseHue) * std::sqrt(std::max(mask, 1e-8f)) + baseHue;
    return hue * (0.95f * mask * mask * (std::min(teamPeak, basePeak) - basePeak) + basePeak);
}

// ----------------------------------------------------------------------------
// The source's maps
// ----------------------------------------------------------------------------

/// A map's top level as it is stored, held at the edges.
class Plane {
public:
    explicit Plane(const tx::Texture* texture) {
        if (texture != nullptr && texture->width() != 0 && texture->height() != 0)
            image_ = std::make_unique<PbrImage>(
                std::make_shared<const tx::Texture>(texture->copyAsFormat(tx::PixelFormat::RGBA8)),
                0, false);
    }
    bool Empty() const {
        return image_ == nullptr;
    }
    u32 Width() const {
        return image_ ? image_->width() : 0;
    }
    u32 Height() const {
        return image_ ? image_->height() : 0;
    }
    Vector4f At(Vector2f uv) const {
        return image_->At(uv, wem::WrapMode::Clamp, wem::WrapMode::Clamp);
    }

private:
    std::unique_ptr<const PbrImage> image_;
};

Vector2f TexelCentre(u64 x, u64 y, u64 width, u64 height) {
    return {(static_cast<f32>(x) + 0.5f) / static_cast<f32>(width),
            (static_cast<f32>(y) + 0.5f) / static_cast<f32>(height)};
}

/// One layer's colour, and the alpha its op would weigh it by.
struct LayerTexel {
    Vector3f color{};
    f32 alpha = 1.0f;
    f32 texelAlpha = 1.0f;
};

LayerTexel ReadLayer(const ColorInput& input, const Plane& plane, Vector2f uv,
                     bool byOwnAlpha = false) {
    Vector4f texel{input.constant[0], input.constant[1], input.constant[2], 1.0f};
    if (!plane.Empty())
        texel = plane.At(uv);
    LayerTexel out;
    out.texelAlpha = texel.w;
    const f32 weight = byOwnAlpha ? texel.w : 1.0f;
    const auto channel = [&](std::size_t c) {
        const f32 read = texel.data[input.splat ? static_cast<std::size_t>(*input.splat) : c];
        const f32 value = read * weight * input.scale[c] + input.bias;
        return std::max(input.clamped ? Saturate(value) : value, 0.0f) * input.gain;
    };
    out.color = {channel(0), channel(1), channel(2)};
    if (input.alpha) {
        const f32 read =
            input.alpha->whole
                ? 1.0f
                : texel.data[static_cast<std::size_t>(input.splat.value_or(tx::Channel::A))];
        const f32 value = read * input.alpha->scale + input.bias;
        out.alpha = std::max(input.clamped ? Saturate(value) : value, 0.0f);
    }
    return out;
}

f32 ReadScalar(const ScalarInput& input, const Plane& plane, Vector2f uv) {
    f32 value =
        plane.Empty() ? input.constant : plane.At(uv).data[static_cast<std::size_t>(input.channel)];
    value *= input.scale;
    return (input.invert ? 1.0f - value : value) * input.postScale + input.bias;
}

/// The reflection map on the game's axes, all its levels of blur.
class ReflectionCube {
public:
    ReflectionCube(const tx::Texture& map, const f32 tint[3], f32 bias)
        : tint_(tint[0], tint[1], tint[2]), bias_(bias) {
        const tx::Texture rgba = map.copyAsFormat(tx::PixelFormat::RGBA8);
        if (rgba.layerCount() >= 6) {
            Fill(rgba.width(), std::max(1u, rgba.mipCount()), [&](u32 side, u32 level) {
                return std::span<const u8>(rgba.mipData(level, side));
            });
            return;
        }
        namespace assets = renderer::assets;
        const i32 width = static_cast<i32>(rgba.width()), height = static_cast<i32>(rgba.height());
        const i32 face = assets::SphereMapCubeFaceSize(width, height);
        std::vector<u8> texels;
        i32 levels = 0;
        if (!assets::BuildCubeFromSphereMap(rgba.mipData(0), width, height, face, texels, levels))
            return;
        std::size_t at = 0;
        Fill(static_cast<u32>(face), static_cast<u32>(levels), [&](u32, u32 level) {
            const std::size_t edge = static_cast<std::size_t>(std::max(1, face >> level));
            const std::span<const u8> texelsOf(texels.data() + at, edge * edge * 4);
            at += texelsOf.size();
            return texelsOf;
        });
    }
    bool Empty() const {
        return faces_[0].empty();
    }

    /// What @p at reflects at @p gloss, tinted.
    Vector3f At(const ViewPoint& at, f32 gloss) const {
        const Vector3f r = at.normal * (2.0f * at.normal.dot(at.eye)) - at.eye;
        const Vector3f direction{r.y, -r.x, r.z}; // the axes its faces are drawn on
        const std::size_t last = faces_[0].size() - 1;
        const f32 blur = Saturate(1.0f - gloss) * static_cast<f32>(last);
        const std::size_t level = static_cast<std::size_t>(blur);
        const Vector3f seen =
            Vector3f::lerp(Seen(direction, level), Seen(direction, std::min(level + 1, last)),
                           blur - static_cast<f32>(level));
        return AtLeast(seen * tint_ + Grey(bias_), 0.0f);
    }

private:
    /// @p texelsOf is asked side by side, each from its sharpest level.
    template <typename Fn>
    void Fill(u32 face, u32 levels, Fn&& texelsOf) {
        for (u32 side = 0; side < 6; ++side) {
            auto texture = std::make_shared<tx::Texture>(
                tx::Texture::create2D(tx::PixelFormat::RGBA8, face, face, levels));
            for (u32 level = 0; level < levels; ++level)
                std::ranges::copy(texelsOf(side, level), texture->mipData(level).begin());
            for (u32 level = 0; level < levels; ++level)
                faces_[side].push_back(std::make_unique<PbrImage>(texture, level, false));
        }
    }

    Vector3f Seen(const Vector3f& d, std::size_t level) const {
        const Vector3f a = Each(d, [](f32 v) { return std::abs(v); });
        std::size_t side = 0;
        Vector2f on{};
        if (a.x >= a.y && a.x >= a.z) {
            side = d.x > 0.0f ? 0 : 1;
            on = Vector2f{d.x > 0.0f ? -d.z : d.z, -d.y} / std::max(a.x, 1e-8f);
        } else if (a.y >= a.z) {
            side = d.y > 0.0f ? 2 : 3;
            on = Vector2f{d.x, d.y > 0.0f ? d.z : -d.z} / std::max(a.y, 1e-8f);
        } else {
            side = d.z > 0.0f ? 4 : 5;
            on = Vector2f{d.z > 0.0f ? d.x : -d.x, -d.y} / std::max(a.z, 1e-8f);
        }
        on = (on + Vector2f{1.0f, 1.0f}) * 0.5f;
        return faces_[side][level]->At(on, wem::WrapMode::Clamp, wem::WrapMode::Clamp).xyz();
    }

    Vector3f tint_{};
    f32 bias_ = 0.0f;
    std::array<std::vector<std::unique_ptr<const PbrImage>>, 6> faces_; ///< By side, then level.
};

/// What StarCraft II makes of one place on the surface, before any light.
struct Surface {
    Vector3f paint{};    ///< The art's colour, already by its share.
    f32 team = 0.0f;     ///< The team colour's share.
    Vector3f specular{}; ///< Finished: the HDR multiplier and the dimming in it.
    f32 exponent = 20.0f;
    f32 gloss = 1.0f;  ///< What the reflection blurs by.
    Vector3f mirror{}; ///< What of the reflection it adds.
};

struct GlowTexel {
    f32 team = 0.0f;  ///< Of the team colour, in StarCraft II's light.
    Vector3f light{}; ///< An additive emissive's own.
};

/// The share of the art past which a place counts as unpainted.
constexpr f32 kUnpainted = 0.005f;

// ----------------------------------------------------------------------------
// One colour of the material, solved
// ----------------------------------------------------------------------------

struct Finish {
    Vector3f base{}; ///< Linear.
    f32 roughness = 1.0f, metalness = 0.0f, team = 0.0f;
};

/// The direct estimate, good to within a few levels of brightness for a plain
/// surface: the toned colour under the key at @ref kLit, over what Reforged's
/// noon lights a white surface to, and the highlight's height matched.
class Estimate {
public:
    explicit Estimate(const SourceLight& light) : light_(light), srgb_(Srgb()) {}

    Finish operator()(const Surface& s) const {
        constexpr f32 kKeySpecular = 1.25f;
        constexpr f32 kFullGloss = 0.35f; ///< The highlight from which a surface counts as glossy.
        Finish out;
        const Vector3f low = Seen(s.paint * kLit), high = Seen((s.paint + Grey(s.team)) * kLit);
        const Vector3f lift = high - low;
        const f32 painted = (lift.x + lift.y + lift.z) / 3.0f, art = color::Peak(low);
        const f32 all = painted + art;
        if (s.team < 0.001f) {
            out.base = low;
        } else {
            out.base = art < 1e-5f ? Grey(all) : low * (all / std::max(art, 1e-6f));
            const f32 share = all > 1e-5f ? painted / all : 0.0f;
            out.team = share * share;
        }

        const f32 shiny = Smoothstep(color::Luminance(s.specular) * kKeySpecular / kFullGloss);
        const f32 width = std::pow(2.0f / (s.exponent + 2.0f), 0.25f);
        out.roughness = 1.0f - 0.75f * shiny;
        const Vector3f plain = (s.paint + Grey(s.team * 0.45f)) * kLit;
        const Vector3f raised =
            AtLeast(Ungraded(plain + s.specular * kKeySpecular) - Ungraded(plain), 0.0f);
        const f32 wider = out.roughness / width, narrower = std::min(width / out.roughness, 1.0f);
        const Vector3f reflect =
            raised * (8.0f / (s.exponent + 2.0f) * wider * wider * narrower * narrower * shiny);
        const f32 body = color::Luminance(out.base), over = color::Luminance(reflect);
        out.metalness = over / std::max(body + over, 1e-6f);
        out.base = Saturate(body > 1e-4f ? out.base * ((body + over) / body) : out.base + reflect);
        return out;
    }

    /// What Reforged has to show, linear and before its colour matrix, for
    /// @p scene toned.
    Vector3f Ungraded(const Vector3f& scene) const {
        return transform_normal(Decode(srgb_, light_.Tone(scene)), kNoonUngrade);
    }

private:
    static constexpr f32 kLit = 0.816f;
    static constexpr f32 kNoonWhite = 0.7f;
    Vector3f Seen(const Vector3f& scene) const {
        return AtLeast(Ungraded(scene) * (1.0f / kNoonWhite), 0.0f);
    }

    const SourceLight& light_;
    const Transfer& srgb_;
};

f32 Logit(f32 v) {
    v = std::clamp(v, 1e-3f, 1.0f - 1e-3f);
    return std::log(v / (1.0f - v));
}
f32 Sigmoid(f32 v) {
    return 1.0f / (1.0f + std::exp(-v));
}

/// A finish in the terms a correction is added in: brightness by ratio, the two
/// shares by their odds, the mask by its root, which the hue is linear in.
struct Packed {
    Vector3f base{};
    f32 roughness = 0.0f, metalness = 0.0f, team = 0.0f;

    static Packed Of(const Finish& f) {
        return {Each(f.base, [](f32 v) { return std::log(std::max(v, 2e-3f)); }),
                Logit(f.roughness), Logit(std::clamp(f.metalness, 0.004f, 0.996f)),
                std::sqrt(std::clamp(f.team, 1e-6f, 1.0f))};
    }
    Finish Open(bool painted) const {
        const f32 root = Saturate(team);
        return {Each(base, [](f32 v) { return std::exp(std::min(v, 0.0f)); }), Sigmoid(roughness),
                Sigmoid(metalness), painted ? root * root : 0.0f};
    }
    void Add(const Packed& o, f32 weight) {
        base += o.base * weight;
        roughness += o.roughness * weight;
        metalness += o.metalness * weight;
        team += o.team * weight;
    }
};

constexpr std::array<f32, 7> kRoughnessGrid = {0.12f, 0.2f, 0.3f, 0.42f, 0.56f, 0.72f, 0.9f};
constexpr std::array<f32, 6> kMetalnessGrid = {0.0f, 0.08f, 0.2f, 0.36f, 0.56f, 0.8f};

/// Tries finishes for one colour after another; what does not depend on the
/// colour is made once.
class Solver {
public:
    Solver(const SourceLight& light, const ReflectionCube* mirror, bool doubleLambert, f32 rim)
        : light_(light), mirror_(mirror), srgb_(Srgb()), ball_(Ball()),
          glint_(AroundHighlight(light.Key())), targetBall_(ball_, rim),
          targetGlint_(AroundHighlight(kNoonLight), rim) {
        for (const ViewPoint& at : ball_)
            ballLight_.push_back(light.At(at, doubleLambert));
        for (const ViewPoint& at : glint_)
            glintLight_.push_back(light.At(at, doubleLambert));
        for (std::size_t r = 0; r < kRoughnessGrid.size(); ++r) {
            targetBall_.LobesAt(kRoughnessGrid[r], gridLobes_[r].ball);
            targetGlint_.LobesAt(kRoughnessGrid[r], gridLobes_[r].glint);
        }
    }

    Finish Solve(const Surface& surface, const Finish& start) const {
        constexpr int kCorrections = 4, kFineCorrections = 2, kRounds = 3;
        const Wanted wanted = WantedOf(surface);
        Best best;
        best.finish = start;
        for (std::size_t r = 0; r < kRoughnessGrid.size(); ++r)
            for (const f32 metalness : kMetalnessGrid)
                Try(wanted, gridLobes_[r], {start.base, kRoughnessGrid[r], metalness, start.team},
                    kCorrections, best);
        Lobes lobes;
        f32 step = 1.0f;
        for (int round = 0; round < kRounds; ++round, step *= 0.5f) {
            constexpr std::array<std::array<f32, 2>, 4> kSteps = {
                {{-1, 0}, {1, 0}, {0, -1}, {0, 1}}};
            for (const auto& [dr, dm] : kSteps) {
                Finish next = best.finish;
                next.roughness = std::clamp(next.roughness + dr * 0.07f * step, 0.1f, 1.0f);
                next.metalness = std::clamp(next.metalness + dm * 0.08f * step, 0.0f, 0.98f);
                targetBall_.LobesAt(next.roughness, lobes.ball);
                targetGlint_.LobesAt(next.roughness, lobes.glint);
                Try(wanted, lobes, next, kFineCorrections, best);
            }
        }
        return best.finish;
    }

private:
    using TurnLight =
        std::array<f32, kTurns>; ///< Luminances over the turn, sorted, about their mean.

    /// The ball under one team colour: each normal's mean colour and how its
    /// brightness moves as the light goes round.
    struct Picture {
        std::array<Vector3f, kNormals> mean; ///< Linear, of the display's mean.
        std::array<TurnLight, kNormals> light;
        Vector3f level{}; ///< The mean colour's logarithm, over the ball.
    };
    struct Wanted {
        std::size_t teams = 1;
        bool painted = false;
        std::array<Picture, kTeams> picture;
        std::array<std::array<Vector3f, kNormals>, kTeams> lab;
        Vector3f level{};
        std::array<f32, kOffPeak.size()> glint;
    };
    struct Lobes {
        std::vector<TargetLight::Lobe> ball, glint;
    };
    struct Best {
        Finish finish;
        f32 error = std::numeric_limits<f32>::max();
    };

    /// @p shown gives the display colour of each of the ball's points.
    template <typename Fn>
    void Take(Picture& out, bool sorted, Fn&& shown) const {
        out.level = {};
        for (std::size_t n = 0; n < kNormals; ++n) {
            Vector3f sum{};
            f32 brightness = 0.0f;
            for (std::size_t t = 0; t < kTurns; ++t) {
                const Vector3f c = shown(n * kTurns + t);
                sum += c;
                out.light[n][t] = color::Luminance(c);
                brightness += out.light[n][t];
            }
            out.mean[n] = Decode(srgb_, sum * (1.0f / static_cast<f32>(kTurns)));
            out.level += Each(out.mean[n], [](f32 v) { return std::log(std::max(v, 2e-4f)); });
            if (sorted) {
                std::sort(out.light[n].begin(), out.light[n].end());
                for (f32& v : out.light[n])
                    v -= brightness / static_cast<f32>(kTurns);
            }
        }
        out.level = out.level * (1.0f / static_cast<f32>(kNormals));
    }

    static f32 GlintOf(std::span<const f32> over, std::size_t angle) {
        const std::size_t eyes = over.size() / kOffPeak.size();
        f32 sum = 0.0f;
        for (std::size_t e = 0; e < eyes; ++e)
            sum += over[angle * eyes + e];
        return sum / static_cast<f32>(eyes);
    }

    Wanted WantedOf(const Surface& s) const {
        Wanted out;
        out.painted = s.team >= kUnpainted;
        out.teams = out.painted ? kTeams : 1;
        const auto over = [&](const ViewPoint& at, const SourceLight::Received& light) {
            const Vector3f highlight = light_.Highlight(light, s.specular, s.exponent);
            return mirror_ != nullptr ? highlight + mirror_->At(at, s.gloss) * s.mirror : highlight;
        };
        std::vector<Vector3f> gloss(ball_.size());
        for (std::size_t i = 0; i < ball_.size(); ++i)
            gloss[i] = over(ball_[i], ballLight_[i]);
        for (std::size_t t = 0; t < out.teams; ++t) {
            const Vector3f colour = s.paint + kTeamColors[t] * s.team;
            Take(out.picture[t], true, [&](std::size_t i) {
                return light_.Tone(colour * ballLight_[i].diffuse + gloss[i]);
            });
            for (std::size_t n = 0; n < kNormals; ++n)
                out.lab[t][n] = color::LinearToLab(out.picture[t].mean[n]);
            out.level += out.picture[t].level * (1.0f / static_cast<f32>(out.teams));
        }

        const Vector3f grey = s.paint + Grey(s.team * kGlintTeam);
        std::vector<f32> glint(glint_.size());
        for (std::size_t i = 0; i < glint_.size(); ++i) {
            const Vector3f body = grey * glintLight_[i].diffuse;
            glint[i] = color::Luminance(light_.Tone(body + over(glint_[i], glintLight_[i])) -
                                        light_.Tone(body));
        }
        for (std::size_t a = 0; a < kOffPeak.size(); ++a)
            out.glint[a] = GlintOf(glint, a);
        return out;
    }

    /// Shades @p f, moves its colour towards what was wanted @p corrections
    /// times, and keeps it in @p best where it comes nearer.
    void Try(const Wanted& wanted, const Lobes& lobes, Finish f, int corrections,
             Best& best) const {
        constexpr f32 kMost = 1.5f; ///< Of one correction, in logarithms.
        const auto held = [&](f32 v) { return std::clamp(v, -kMost, kMost); };
        const auto ratio = [&](const Vector3f& want, const Vector3f& got) {
            return Each(want - got, [&](f32 v) { return std::exp(held(v)); });
        };
        std::array<Picture, kTeams> got;
        for (int step = 0; step <= corrections; ++step) {
            Vector3f level{};
            std::array<Vector3f, kTeams> blended;
            for (std::size_t t = 0; t < wanted.teams; ++t) {
                blended[t] = TeamBlend(f.base, f.team, LinearTeams()[t]);
                Take(got[t], step == corrections, [&](std::size_t i) {
                    return targetBall_.Shown(srgb_, i, &lobes.ball[i], blended[t], f.metalness);
                });
                level += got[t].level * (1.0f / static_cast<f32>(wanted.teams));
            }
            if (step == corrections)
                break;
            if (wanted.painted) {
                for (std::size_t t = 0; t < wanted.teams; ++t)
                    blended[t] =
                        AtLeast(blended[t], 1e-5f) * ratio(wanted.picture[t].level, got[t].level);
                Unblend(blended, f);
            } else {
                f.base = Each(f.base * ratio(wanted.level, level),
                              [](f32 v) { return std::clamp(v, 1e-4f, 1.0f); });
            }
        }
        const f32 error = ErrorOf(wanted, got) + kGlintWeight * GlintError(wanted, lobes, f);
        if (error < best.error)
            best = {f, error};
    }

    /// The colour by CIELAB, and the course of the brightness over the turn,
    /// sorted: where on the turn a highlight falls does not matter.
    f32 ErrorOf(const Wanted& wanted, const std::array<Picture, kTeams>& got) const {
        f32 error = 0.0f;
        for (std::size_t t = 0; t < wanted.teams; ++t)
            for (std::size_t n = 0; n < kNormals; ++n) {
                const Vector3f apart = wanted.lab[t][n] - color::LinearToLab(got[t].mean[n]);
                f32 course = 0.0f;
                for (std::size_t i = 0; i < kTurns; ++i) {
                    const f32 d = (wanted.picture[t].light[n][i] - got[t].light[n][i]) * 100.0f;
                    course += d * d;
                }
                error += apart.dot(apart) + course / static_cast<f32>(kTurns);
            }
        return error / static_cast<f32>(wanted.teams * kNormals);
    }

    /// How a highlight falls off from its own middle, which is what makes a
    /// surface look glossy, wherever each game's light puts it.
    f32 GlintError(const Wanted& wanted, const Lobes& lobes, const Finish& f) const {
        static const Vector3f grey = Grey(color::SrgbToLinear(kGlintTeam));
        const Vector3f colour = TeamBlend(f.base, f.team, grey);
        const std::size_t eyes = targetGlint_.Size() / kOffPeak.size();
        f32 error = 0.0f;
        for (std::size_t a = 0; a < kOffPeak.size(); ++a) {
            f32 over = 0.0f;
            for (std::size_t e = 0; e < eyes; ++e) {
                const std::size_t i = a * eyes + e;
                over += color::Luminance(
                    targetGlint_.Shown(srgb_, i, &lobes.glint[i], colour, f.metalness) -
                    targetGlint_.Shown(srgb_, i, nullptr, colour, f.metalness));
            }
            const f32 d = (wanted.glint[a] - over / static_cast<f32>(eyes)) * 100.0f;
            error += d * d * kOffPeakWeight[a];
        }
        return error;
    }

    /// The base colour and mask whose paint comes nearest to @p wanted, one
    /// linear colour per team. For each mask the base is what the paint leaves,
    /// with all or less of its red: Reforged mixes in linear light, where blue
    /// over grey turns violet, and a base that leans to cyan holds it. The hue
    /// counts three times more than the rest.
    static void Unblend(const std::array<Vector3f, kTeams>& wanted, Finish& f) {
        constexpr int kMasks = 20;
        constexpr std::array<f32, 5> kReds = {1.0f, 0.7f, 0.4f, 0.15f, 0.0f};
        constexpr f32 kHueWeight = 3.0f;
        const auto& teams = LinearTeams();
        f32 peak = 0.0f;
        std::array<Vector3f, kTeams> hues, want;
        for (std::size_t t = 0; t < kTeams; ++t) {
            peak += color::Peak(wanted[t]) / static_cast<f32>(kTeams);
            hues[t] = teams[t] * (1.0f / color::Peak(teams[t]));
            want[t] = OkLab(Saturate(wanted[t]));
        }
        peak = std::clamp(peak, 1e-4f, 1.0f);
        const auto chroma = [](const Vector3f& lab) {
            return std::sqrt(lab.y * lab.y + lab.z * lab.z);
        };
        f32 least = std::numeric_limits<f32>::max();
        for (int m = 0; m <= kMasks; ++m) {
            const f32 root = static_cast<f32>(m) / static_cast<f32>(kMasks);
            Vector3f left{};
            for (std::size_t t = 0; t < kTeams; ++t)
                left += AtLeast(wanted[t] - hues[t] * (peak * root), 0.0f) *
                        (1.0f / static_cast<f32>(kTeams));
            left += Grey(1e-5f);
            for (const f32 red : kReds) {
                Vector3f base{left.x * red, left.y, left.z};
                base = base * (peak / color::Peak(base));
                f32 error = 0.0f;
                for (std::size_t t = 0; t < kTeams && error < least; ++t) {
                    const Vector3f got = OkLab(Saturate(TeamBlend(base, root * root, teams[t])));
                    const Vector3f apart = want[t] - got;
                    error += apart.dot(apart) + 2.0f * kHueWeight *
                                                    (chroma(want[t]) * chroma(got) -
                                                     want[t].y * got.y - want[t].z * got.z);
                }
                if (error < least) {
                    least = error;
                    f.base = base;
                    f.team = root * root;
                }
            }
        }
    }

    static constexpr f32 kGlintTeam = 0.3f; ///< The grey a team colour stands for there.
    static constexpr f32 kGlintWeight = 2.0f;

    const SourceLight& light_;
    const ReflectionCube* mirror_;
    const Transfer& srgb_;
    std::vector<ViewPoint> ball_, glint_;
    std::vector<SourceLight::Received> ballLight_, glintLight_;
    TargetLight targetBall_, targetGlint_;
    std::array<Lobes, kRoughnessGrid.size()> gridLobes_;
};

// ----------------------------------------------------------------------------
// The colours a material is made of
// ----------------------------------------------------------------------------

/// A surface as a point whose distances are how differently it looks.
using Feature = std::array<f32, 11>;

Feature FeatureOf(const Surface& s) {
    const auto shown = [](f32 v, f32 rate) { return 0.8f * (1.0f - std::exp(-rate * v)); };
    return {s.paint.x,
            s.paint.y,
            s.paint.z,
            0.7f * (1.0f - s.team),
            shown(s.specular.x, 1.6f),
            shown(s.specular.y, 1.6f),
            shown(s.specular.z, 1.6f),
            0.6f * std::log2(std::max(s.exponent, 0.5f)) / 9.0f,
            shown(s.mirror.x, 1.0f),
            shown(s.mirror.y, 1.0f),
            shown(s.mirror.z, 1.0f)};
}

f32 Apart(const Feature& a, const Feature& b) {
    f32 sum = 0.0f;
    for (std::size_t i = 0; i < a.size(); ++i)
        sum += (a[i] - b[i]) * (a[i] - b[i]);
    return sum;
}

struct PaletteColor {
    Feature at{};
    Packed correction; ///< The solution less the estimate.
};

constexpr std::size_t kPaletteSize = 48;
constexpr std::size_t kPaletteSamples = 12000;

/// @p surfaces' most typical, by k-means from a fixed draw: one input gives one
/// map, whatever else is running.
std::vector<std::pair<Feature, Surface>> PaletteOf(const std::vector<Surface>& surfaces) {
    constexpr int kRounds = 12;
    std::vector<Feature> at(surfaces.size());
    std::transform(surfaces.begin(), surfaces.end(), at.begin(), FeatureOf);
    std::mt19937 draw(0x5C2F0A6Eu);
    std::vector<std::size_t> order(surfaces.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    const std::size_t count = std::min(kPaletteSize, surfaces.size());
    std::vector<Feature> centre(count);
    for (std::size_t i = 0; i < count; ++i) {
        std::swap(order[i], order[i + draw() % (order.size() - i)]);
        centre[i] = at[order[i]];
    }
    std::vector<std::size_t> nearest(at.size(), 0), members(count, 0);
    for (int round = 0; round < kRounds; ++round) {
        for (std::size_t i = 0; i < at.size(); ++i) {
            f32 least = std::numeric_limits<f32>::max();
            for (std::size_t c = 0; c < count; ++c)
                if (const f32 d = Apart(at[i], centre[c]); d < least)
                    least = d, nearest[i] = c;
        }
        std::vector<std::array<f64, 11>> sum(count, std::array<f64, 11>{});
        std::fill(members.begin(), members.end(), 0);
        for (std::size_t i = 0; i < at.size(); ++i) {
            ++members[nearest[i]];
            for (std::size_t d = 0; d < at[i].size(); ++d)
                sum[nearest[i]][d] += at[i][d];
        }
        for (std::size_t c = 0; c < count; ++c)
            for (std::size_t d = 0; members[c] != 0 && d < centre[c].size(); ++d)
                centre[c][d] = static_cast<f32>(sum[c][d] / static_cast<f64>(members[c]));
    }
    std::vector<Surface> mean(count, Surface{.exponent = 0.0f, .gloss = 0.0f});
    for (std::size_t i = 0; i < surfaces.size(); ++i) {
        const f32 share = 1.0f / static_cast<f32>(members[nearest[i]]);
        Surface& into = mean[nearest[i]];
        into.paint += surfaces[i].paint * share;
        into.team += surfaces[i].team * share;
        into.specular += surfaces[i].specular * share;
        into.exponent += surfaces[i].exponent * share;
        into.gloss += surfaces[i].gloss * share;
        into.mirror += surfaces[i].mirror * share;
    }
    std::vector<std::pair<Feature, Surface>> out;
    for (std::size_t c = 0; c < count; ++c)
        if (members[c] != 0)
            out.emplace_back(centre[c], mean[c]);
    return out;
}

} // namespace

// ----------------------------------------------------------------------------
// The whole material
// ----------------------------------------------------------------------------

struct Sc2ReforgedLook::State {
    struct Texel {
        u8 base[3] = {0, 0, 0}; ///< sRGB.
        u8 roughness = 255, metalness = 0, team = 0;
    };

    explicit State(const Sc2LookSource& of)
        : source(of), light(of.heroes), estimate(light), diffuse(of.diffuse.texture),
          decal(of.decal.texture), specular(of.specular.texture), gloss(of.gloss.texture),
          mask(of.reflectionMask.texture), teamGlow(of.teamGlow.texture), glow(of.glow.texture) {
        if (of.reflection != nullptr) {
            mirror.emplace(*of.reflection, of.reflectionTint, of.reflectionBias);
            if (mirror->Empty())
                mirror.reset();
        }
        Solve();
    }

    void Solve();
    Surface SurfaceAt(Vector2f uv) const;
    Finish FinishOf(const Surface& surface) const;
    GlowTexel GlowAt(Vector2f uv) const;
    const std::vector<Texel>& TexelsAt(u32 w, u32 h);
    std::optional<Sc2LookGlow> OpenGlow(tx::Texture& orm) const;

    const Sc2LookSource source;
    const SourceLight light;
    const Estimate estimate;
    const Plane diffuse, decal, specular, gloss, mask, teamGlow, glow;
    std::optional<ReflectionCube> mirror;
    std::vector<PaletteColor> palette;
    std::vector<Texel>
        texels; ///< The last grid asked for, which the other map is most often on too.
    u32 width = 0, height = 0;
};

Surface Sc2ReforgedLook::State::SurfaceAt(Vector2f uv) const {
    Surface out;
    const LayerTexel art = ReadLayer(source.diffuse, diffuse, uv, source.teamMasked);
    out.paint = art.color * art.alpha;
    if (source.teamMasked)
        out.team =
            (1.0f - art.texelAlpha) * source.diffuse.scale[0] * source.diffuse.gain * art.alpha;
    if (!decal.Empty()) {
        const LayerTexel over = ReadLayer(source.decal, decal, uv);
        const f32 weight = source.decal.alpha ? over.alpha : over.texelAlpha;
        switch (source.decalOp) {
        case DecalOp::Mod:
        case DecalOp::Mod2x: {
            const Vector3f by = over.color * (source.decalOp == DecalOp::Mod2x ? 2.0f : 1.0f);
            out.paint = out.paint * by;
            out.team *= color::Luminance(by);
            break;
        }
        case DecalOp::AddScaled:
            out.paint += over.color * weight;
            break;
        case DecalOp::Add:
            out.paint += over.color;
            break;
        case DecalOp::Lerp:
            out.paint = out.paint * (1.0f - Saturate(weight)) + over.color * Saturate(weight);
            out.team *= 1.0f - Saturate(weight);
            break;
        }
    }

    const f32 glossy = ReadScalar(source.gloss, gloss, uv);
    out.exponent = std::max(source.exponent * glossy * glossy, 1e-4f);
    out.specular = ReadLayer(source.specular, specular, uv).color;
    if (source.simulateRoughness) {
        // FakeEnergyConservingSpec (psmaterial.fx:203), and the reflection's blur.
        const f32 p = std::clamp(out.exponent, 1.0f, 512.0f);
        out.specular = out.specular * Saturate(-0.000004444f * p * p + 0.004333f * p + 0.0020834f);
        out.gloss = Saturate(glossy);
    }
    if (mirror) {
        const LayerTexel by = ReadLayer(source.reflectionMask, mask, uv);
        out.mirror = by.color * by.alpha;
    }
    return out;
}

GlowTexel Sc2ReforgedLook::State::GlowAt(Vector2f uv) const {
    GlowTexel out;
    out.team = std::max(ReadScalar(source.teamGlow, teamGlow, uv), 0.0f);
    const LayerTexel beside = ReadLayer(source.glow, glow, uv);
    out.light = beside.color * beside.alpha;
    return out;
}

void Sc2ReforgedLook::State::Solve() {
    // Spread over the map rather than drawn: a golden step along the rows.
    const u64 across = std::max(diffuse.Width(), 1u), down = std::max(diffuse.Height(), 1u);
    const std::size_t samples =
        static_cast<std::size_t>(std::min<u64>(across * down, kPaletteSamples));
    std::vector<Surface> surfaces(samples);
    for (std::size_t i = 0; i < samples; ++i) {
        const u64 at = across * down * i / samples;
        const f64 slide = static_cast<f64>(at % across) / static_cast<f64>(across) +
                          0.6180339887 * static_cast<f64>(i);
        const u64 column = static_cast<u64>((slide - std::floor(slide)) * static_cast<f64>(across));
        surfaces[i] =
            SurfaceAt(TexelCentre(std::min(column, across - 1), at / across, across, down));
    }
    const std::vector<std::pair<Feature, Surface>> typical = PaletteOf(surfaces);
    const Solver solver(light, mirror ? &*mirror : nullptr, source.doubleLambert, source.rim);
    palette.resize(typical.size());
    const u32 count = static_cast<u32>(typical.size());
    ForRowBands(count, count, [&](u32 i, u32, u32) {
        const Surface& surface = typical[i].second;
        const Finish start = estimate(surface);
        palette[i].at = typical[i].first;
        palette[i].correction = Packed::Of(solver.Solve(surface, start));
        palette[i].correction.Add(Packed::Of(start), -1.0f);
    });
}

Finish Sc2ReforgedLook::State::FinishOf(const Surface& surface) const {
    constexpr std::size_t kNear = 4;
    Packed out = Packed::Of(estimate(surface));
    const Feature at = FeatureOf(surface);
    std::array<std::pair<f32, const PaletteColor*>, kNear> near;
    near.fill({std::numeric_limits<f32>::max(), nullptr});
    for (const PaletteColor& color : palette) {
        const f32 d = Apart(at, color.at);
        if (d >= near.back().first)
            continue;
        std::size_t place = kNear - 1;
        for (; place > 0 && near[place - 1].first > d; --place)
            near[place] = near[place - 1];
        near[place] = {d, &color};
    }
    f32 all = 0.0f;
    for (auto& [distance, color] : near) {
        distance = color != nullptr ? 1.0f / (distance + 1e-4f) : 0.0f;
        all += distance;
    }
    for (const auto& [weight, color] : near)
        if (color != nullptr)
            out.Add(color->correction, weight / all);
    return out.Open(surface.team >= kUnpainted);
}

const std::vector<Sc2ReforgedLook::State::Texel>& Sc2ReforgedLook::State::TexelsAt(u32 w, u32 h) {
    if (w == width && h == height)
        return texels;
    width = w;
    height = h;
    texels.resize(static_cast<std::size_t>(w) * h);
    const Transfer& srgb = Srgb();
    ForRowBands(h, RowBandsFor(h), [&](u32, u32 y0, u32 y1) {
        for (u32 y = y0; y < y1; ++y)
            for (u32 x = 0; x < w; ++x) {
                const Finish finish = FinishOf(SurfaceAt(TexelCentre(x, y, w, h)));
                const Vector3f base = Encode(srgb, finish.base);
                texels[static_cast<std::size_t>(y) * w + x] = {{color::UnitToByte(base.x),
                                                                color::UnitToByte(base.y),
                                                                color::UnitToByte(base.z)},
                                                               color::UnitToByte(finish.roughness),
                                                               color::UnitToByte(finish.metalness),
                                                               color::UnitToByte(finish.team)};
            }
    });
    return texels;
}

/// Reforged's emissive is a map the team mask tints, so a team glow is a grey
/// map over an open mask; its strengths are those that look nearest over the
/// four team colours, StarCraft II's curve holding it back and Reforged's not.
std::optional<Sc2LookGlow> Sc2ReforgedLook::State::OpenGlow(tx::Texture& orm) const {
    constexpr f32 kLeastGlow = 0.05f;
    const u32 w = orm.width(), h = orm.height();
    std::vector<GlowTexel> glows(static_cast<std::size_t>(w) * h);
    const u32 bands = RowBandsFor(h);
    std::vector<f32> most(bands, 0.0f);
    ForRowBands(h, bands, [&](u32 band, u32 y0, u32 y1) {
        for (u32 y = y0; y < y1; ++y)
            for (u32 x = 0; x < w; ++x) {
                GlowTexel& at = glows[static_cast<std::size_t>(y) * w + x];
                at = GlowAt(TexelCentre(x, y, w, h));
                most[band] = std::max(most[band], at.team);
            }
    });
    const f32 brightest = *std::max_element(most.begin(), most.end());
    if (brightest <= kLeastGlow)
        return std::nullopt;

    constexpr std::size_t kLevels = 48, kGains = 73;
    const Transfer& srgb = Srgb();
    std::array<f32, kGains> gains{};
    for (std::size_t g = 1; g < kGains; ++g)
        gains[g] =
            0.02f * std::pow(16.0f / 0.02f, static_cast<f32>(g - 1) / static_cast<f32>(kGains - 2));
    std::array<f32, kLevels> gainOf{};
    for (std::size_t level = 0; level < kLevels; ++level) {
        const f32 strength = brightest * static_cast<f32>(level) / static_cast<f32>(kLevels - 1);
        std::array<f32, kGains> error{};
        for (std::size_t t = 0; t < kTeams; ++t) {
            const Vector3f body = Grey(0.12f) + kTeamColors[t] * 0.25f;
            const Vector3f want =
                color::LinearToLab(Decode(srgb, light.Tone(body + kTeamColors[t] * strength)));
            const Vector3f lit = estimate.Ungraded(body);
            for (std::size_t g = 0; g < kGains; ++g) {
                const Vector3f apart = want - color::LinearToLab(Saturate(transform_normal(
                                                  lit + LinearTeams()[t] * gains[g], kNoonGrade)));
                error[g] += std::sqrt(apart.dot(apart));
            }
        }
        gainOf[level] = gains[static_cast<std::size_t>(
            std::min_element(error.begin(), error.end()) - error.begin())];
        if (level > 0)
            gainOf[level] = std::max(gainOf[level], gainOf[level - 1]);
    }

    const std::span<u8> pixels = orm.mipData(0);
    const Vector3f unlit = estimate.Ungraded(Grey(0.15f));
    std::vector<Vector3f> lights(glows.size());
    std::vector<f32> peaks(glows.size());
    std::vector<std::array<f64, 2>> sums(bands); ///< The team's light, and all of it.
    ForRowBands(h, bands, [&](u32 band, u32 y0, u32 y1) {
        for (std::size_t i = static_cast<std::size_t>(y0) * w; i < static_cast<std::size_t>(y1) * w;
             ++i) {
            const GlowTexel& at = glows[i];
            const f32 level = std::min(at.team / brightest * static_cast<f32>(kLevels - 1),
                                       static_cast<f32>(kLevels - 1) - 1e-3f);
            const std::size_t below = static_cast<std::size_t>(level);
            f32 gain = gainOf[below] +
                       (gainOf[below + 1] - gainOf[below]) * (level - static_cast<f32>(below));
            const f32 open = std::max(Smoothstep((1.0f - std::exp(-1.6f * at.team)) / 0.12f),
                                      static_cast<f32>(pixels[i * 4 + 3]) / 255.0f);
            pixels[i * 4 + 3] = color::UnitToByte(open);
            // Light under a mask that is not open yet would show white.
            gain = std::min(gain, 0.03f / (1.0f - open + 1e-3f));
            lights[i] =
                Grey(gain) + AtLeast(estimate.Ungraded(at.light + Grey(0.15f)) - unlit, 0.0f);
            peaks[i] = color::Peak(lights[i]);
            sums[band][0] += gain;
            sums[band][1] += color::Luminance(lights[i]);
        }
    });

    // The gain is the brightest texel's but for one in two thousand.
    std::vector<f32> ranked = peaks;
    const auto rank =
        ranked.begin() + static_cast<std::ptrdiff_t>(static_cast<f64>(ranked.size() - 1) * 0.9995);
    std::nth_element(ranked.begin(), rank, ranked.end());
    Sc2LookGlow out{tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h, 1), std::max(*rank, 1e-3f)};
    std::array<f64, 2> sum{};
    for (const std::array<f64, 2>& band : sums) {
        sum[0] += band[0];
        sum[1] += band[1];
    }
    if (sum[1] > 0.0)
        out.teamShare = static_cast<f32>(std::min(sum[0] / sum[1], 1.0));
    const std::span<u8> to = out.map.mipData(0);
    for (std::size_t i = 0; i < lights.size(); ++i) {
        const Vector3f shown = Encode(srgb, lights[i] * (1.0f / out.gain));
        to[i * 4] = color::UnitToByte(shown.x);
        to[i * 4 + 1] = color::UnitToByte(shown.y);
        to[i * 4 + 2] = color::UnitToByte(shown.z);
        to[i * 4 + 3] = 255;
    }
    return out;
}

Sc2ReforgedLook::Sc2ReforgedLook(const Sc2LookSource& source)
    : state_(std::make_unique<State>(source)) {}
Sc2ReforgedLook::~Sc2ReforgedLook() = default;
Sc2ReforgedLook::Sc2ReforgedLook(Sc2ReforgedLook&&) noexcept = default;
Sc2ReforgedLook& Sc2ReforgedLook::operator=(Sc2ReforgedLook&&) noexcept = default;

std::optional<Sc2LookGlow> Sc2ReforgedLook::PaintOrm(tx::Texture& orm) {
    const std::vector<State::Texel>& texels = state_->TexelsAt(orm.width(), orm.height());
    const std::span<u8> pixels = orm.mipData(0);
    for (std::size_t i = 0; i < texels.size(); ++i) {
        pixels[i * 4 + 1] = texels[i].roughness;
        pixels[i * 4 + 2] = texels[i].metalness;
        pixels[i * 4 + 3] = texels[i].team;
    }
    return state_->OpenGlow(orm);
}

void Sc2ReforgedLook::PaintBase(tx::Texture& base) {
    const std::vector<State::Texel>& texels = state_->TexelsAt(base.width(), base.height());
    const std::span<u8> pixels = base.mipData(0);
    for (std::size_t i = 0; i < texels.size(); ++i)
        std::copy_n(texels[i].base, 3, pixels.begin() + static_cast<std::ptrdiff_t>(i * 4));
}

} // namespace whiteout::flakes

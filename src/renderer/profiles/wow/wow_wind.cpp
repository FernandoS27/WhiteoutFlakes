#include "renderer/profiles/wow/wow_wind.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::wow {

namespace {

// `0x143838A90`.
constexpr u32 kRngTable[64] = {
    0x9927148E, 0x08C7AAFD, 0x1F3EE6D5, 0xDA55BBF6, 0x6A4AA075, 0xFF97BDE8, 0x9FBC9BDE, 0x46A18A81,
    0x63E30B6E, 0x5D6C7A76, 0xCA69D388, 0x25B947C3, 0x3FA2AB83, 0xBA7C41A6, 0x0195ACE5, 0xC109CF7E,
    0x717062D9, 0x0205DB8D, 0x54EF8724, 0x3037D4C6, 0x7BCB1BD0, 0xECD8E4B8, 0xDCADCE49, 0xC494A913,
    0x0DAE398F, 0x0EDD5218, 0x85F5FA78, 0x6DAFD258, 0x3B53B2A4, 0xBE50A551, 0x11F42DFC, 0xF1169848,
    0x663DDF86, 0x2F2E445E, 0x176B0736, 0xB64C298B, 0xE75F89E2, 0xE121A7CD, 0xED65C94D, 0x239CEEFE,
    0x04B77D33, 0x402A9A9E, 0xF35B10B3, 0x921C7782, 0x571E4E20, 0x8C067222, 0xFB732C67, 0xBF0AC259,
    0x0CF95C79, 0x68121A28, 0x42193474, 0xF884C0B1, 0x9D15F038, 0x6F3AF260, 0x91EB90B4, 0x61357F1D,
    0x5603325A, 0x932BC5A3, 0x434B0F80, 0x3CE0A8F7, 0x2664D196, 0x4FCC45D7, 0xB5E9B0C8, 0xEA31D600,
};

u32 Ror(u32 x, u32 n) {
    return (x >> n) | (x << (32u - n));
}

// A byte offset stepped back by `lag`, wrapping inside the 256-byte table.
u32 StepBack(u32 offset, u32 lag, u32 wrap) {
    return offset >= lag ? offset - lag : offset + wrap;
}

constexpr f32 kWrap[3] = {31.415928f, 50.265484f, 18.849556f}; // 10π, 16π, 6π

} // namespace

WowWindRng::WowWindRng(u32 seed) : acc_(seed) {
    offsets_ = ((seed + 17u * (seed / 47u)) << 26) | ((seed % 53u) << 18) | (4u * (seed % 61u)) |
               ((seed % 59u) << 10);
}

u32 WowWindRng::Next() {
    u32 b3 = offsets_ >> 24, b2 = (offsets_ >> 16) & 0xFF, b1 = (offsets_ >> 8) & 0xFF,
        b0 = offsets_ & 0xFF;
    b3 = StepBack(b3, 4, 184);
    b2 = StepBack(b2, 12, 200);
    b1 = StepBack(b1, 24, 212);
    b0 = StepBack(b0, 28, 216);
    const u32 v = kRngTable[b0 / 4] ^ Ror(kRngTable[b1 / 4], 29) ^ Ror(kRngTable[b2 / 4], 30) ^
                  Ror(kRngTable[b3 / 4], 31);
    offsets_ = b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
    acc_ += v;
    return acc_;
}

f32 WowWindRng::SignedUnit() {
    const u32 u = Next();
    const u32 bits = (u & 0x7FFFFFu) | 0x3F800000u;
    f32 f;
    std::memcpy(&f, &bits, 4);
    return (u & 0x80000000u) ? 2.0f - f : f - 2.0f;
}

void WowWindSource::SetRow(std::optional<io::wow::WindSettingsRow> row) {
    row_ = row;
    rng_ = WowWindRng(0);
    magnitude_ = 0.0f;
    direction_ = {0.0f, 0.0f, 0.0f};
    vector_ = {0.0f, 0.0f, 0.0f};
    lastStepMs_ = 0;
    clockSec_ = 0.0;
}

void WowWindSource::Advance(f32 dtSec) {
    clockSec_ += dtSec;
    Update(static_cast<u32>(clockSec_ * 1000.0), dtSec);
}

void WowWindSource::Update(u32 curTimeMs, f32 dtSec) {
    if (!row_ || curTimeMs - lastStepMs_ < 150u)
        return;
    lastStepMs_ = curTimeMs;
    Step(dtSec);
}

void WowWindSource::Step(f32 dtSec) {
    if (!row_)
        return;
    const io::wow::WindSettingsRow& r = *row_;
    const f32 maxStep = std::min(r.maxStepMag, 0.5f);
    f32 s = rng_.SignedUnit() * dtSec;
    s = s < -maxStep ? -maxStep : std::min(maxStep, s);
    const f32 m = s + magnitude_;
    const f32 low = r.baseMag - r.varianceMagUnder;
    magnitude_ = m < low ? low : std::min(r.baseMag + r.varianceMagOver, m);

    const f32 base[3] = {r.baseDir.x, r.baseDir.y, r.baseDir.z};
    const f32 var[3] = {r.varianceDir.x, r.varianceDir.y, r.varianceDir.z};
    const f32 step[3] = {r.maxStepDir.x, r.maxStepDir.y, r.maxStepDir.z};
    f32 cur[3] = {direction_.x, direction_.y, direction_.z};
    for (int i = 0; i < 3; ++i) {
        const f32 c = rng_.SignedUnit() * step[i] + cur[i];
        const f32 lo = base[i] - var[i];
        cur[i] = c < lo ? lo : std::min(var[i] + base[i], c);
    }
    const f32 len2 = cur[0] * cur[0] + cur[1] * cur[1] + cur[2] * cur[2];
    if (len2 > 2.3841858e-7f) { // 2^-22
        const f32 inv = 1.0f / std::sqrt(len2);
        for (f32& c : cur)
            c *= inv;
    }
    direction_ = {cur[0], cur[1], cur[2]};
    vector_ = {magnitude_ * cur[0], magnitude_ * cur[1], magnitude_ * cur[2]};
}

f32 WowWindSource::Speed() const {
    return std::sqrt(vector_.x * vector_.x + vector_.y * vector_.y + vector_.z * vector_.z);
}

f32 WowWindFalloff(f32 cameraDistanceYards) {
    const f32 f = 1.75f - cameraDistanceYards * 0.0058823530f; // 1/170
    return f < 0.0f ? 0.0f : std::min(f, 1.0f);
}

f32 WowWindScale(f32 modelXAxisLength) {
    return std::min(modelXAxisLength, 1.25f);
}

void WowWindPhase::Advance(f32 increment) {
    // The client folds the three in the order 0, 2, 1; they are independent.
    for (int i = 0; i < 3; ++i)
        p[i] = std::fmod(increment + p[i], kWrap[i]);
}

Matrix44f WowWindPaletteEntry(f32 scale, f32 falloff, const Vector3f& multiplier,
                              const WowWindPhase& phase) {
    Matrix44f m = Matrix44f::identity();
    m.data[1][0] = scale;
    m.data[1][1] = falloff * 0.325f;
    m.data[1][2] = falloff * 0.15f;
    m.data[1][3] = 0.0f;
    // X and Y swapped: the shader's x term takes Multiplier[1].
    m.data[2][0] = multiplier.y;
    m.data[2][1] = multiplier.x;
    m.data[2][2] = multiplier.z;
    m.data[2][3] = 0.0f;
    const bool live = falloff > 0.0f;
    m.data[3][0] = live ? phase.p[0] : 0.0f;
    m.data[3][1] = live ? phase.p[1] : 0.0f;
    m.data[3][2] = live ? phase.p[2] : 0.0f;
    m.data[3][3] = 1.0f;
    return m;
}

Vector3f WowWindOffset(const Matrix44f& entry, const Vector3f& position, f32 weight) {
    // The GPU rows are the entry's columns (bls::PackBone's transposed 4x3).
    const auto column = [&](int k) {
        return Vector4f{entry.data[0][k], entry.data[1][k], entry.data[2][k], entry.data[3][k]};
    };
    const Vector4f g0 = column(0), g1 = column(1), g2 = column(2);
    const f32 dz = std::cos(position.z + g2.w) * (g0.y * g2.y) * weight * g2.z;
    const f32 dx = std::sin(position.x + g0.w) * (g0.y * g1.y) * weight * g0.z;
    const f32 dy = std::cos(position.y + g1.w) * (g0.y * g1.y) * weight * g1.z;
    return {dx, dy, dz};
}

} // namespace whiteout::flakes::renderer::profiles::wow

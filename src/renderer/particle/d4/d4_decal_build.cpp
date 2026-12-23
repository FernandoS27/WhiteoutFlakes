// The decal builder (`sub_140FEDB10`): each particle a box its material is
// projected through, placed by the billboard's facing, roll and size.
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/particle/output/particle_draw.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

// The most decals a frame holds.
constexpr usize kMaxDecals = 2048;
// A decal's box starts this far behind its particle.
constexpr f32 kNear = 0.001f;

f32 Linear(u8 byte) {
    return std::pow(static_cast<f32>(byte) * 0.0039215689f, 2.2f);
}

Vector4f LinearColor(u8 r, u8 g, u8 b, u8 a) {
    return {Linear(r), Linear(g), Linear(b), static_cast<f32>(a) * 0.0039215689f};
}

// `sub_14074A310`: the world seen from @p eye along @p dir, @p up's side up.
Mat4 LookAlong(const Vector3f& eye, const Vector3f& dir, const Vector3f& up) {
    const auto unit = [](Vector3f v) {
        const f32 n = std::sqrt((v.y * v.y + v.x * v.x) + v.z * v.z);
        if (n > 0.000001f)
            v = {v.x * (1.0f / n), v.y * (1.0f / n), v.z * (1.0f / n)};
        return v;
    };
    const Vector3f f = unit(dir);
    const Vector3f r = unit({up.z * f.y - up.y * f.z, up.x * f.z - up.z * f.x, up.y * f.x - up.x * f.y});
    const Vector3f u{r.y * f.z - r.z * f.y, r.z * f.x - r.x * f.z, r.x * f.y - r.y * f.x};
    const auto along = [&](const Vector3f& a) { return (a.y * eye.y + a.x * eye.x) + a.z * eye.z; };
    return {r.x, u.x, -f.x, 0.0f, r.y,       u.y,       -f.y,     0.0f,
            r.z, u.z, -f.z, 0.0f, -along(r), -along(u), along(f), 1.0f};
}

// `sub_140750BC0` over `sub_140750B10`: @p m's inverse, by cofactors; the
// identity where its determinant is near nothing.
std::array<f32, 9> Inverse(const std::array<f32, 9>& m) {
    const f32 det = ((((m[0] * m[4] * m[8] - m[5] * m[0] * m[7]) + m[1] * m[5] * m[6]) - m[3] * m[1] * m[8]) +
                     m[2] * m[3] * m[7]) -
                    m[2] * m[4] * m[6];
    if (std::fabs(det) <= 0.000001f)
        return {1, 0, 0, 0, 1, 0, 0, 0, 1};
    std::array<f32, 9> o{m[4] * m[8] - m[7] * m[5], m[7] * m[2] - m[8] * m[1], m[5] * m[1] - m[4] * m[2],
                         m[5] * m[6] - m[8] * m[3], m[8] * m[0] - m[6] * m[2], m[3] * m[2] - m[5] * m[0],
                         m[3] * m[7] - m[6] * m[4], m[6] * m[1] - m[0] * m[7], m[0] * m[4] - m[3] * m[1]};
    const f32 k = 1.0f / det;
    for (f32& e : o)
        e = k * e;
    return o;
}

} // namespace

// Every sum below is in the game's order, which the golden holds to the bit.
D4GameDecal MakeDecal(const DecalRecord& d) {
    D4GameDecal r{};
    // Its size: the height the frame's aspect stretches, each cut to what of
    // the frame is not clear.
    const f32 across = d.trim.x * (d.axes.x * d.scale);
    const f32 down = d.trim.y * ((d.scale * d.aspect) * d.axes.y);
    // The facing's frame, turned; a roll of 0 turns a decal half about. X runs
    // down the decal, Y across it, Z out of the surface.
    f32 s, c;
    SinCos((3.1415927f - d.roll) * 0.5f, s, c);
    const Quat& f = d.frame;
    const Quat q{f.x * c + f.y * s, f.y * c - f.x * s, f.z * c + f.w * s, f.w * c - f.z * s};

    Vector3f p = d.pos;
    if (d.alignment >= 1 && d.alignment <= 8) {
        // Which edge or corner the particle holds: -1, 0 or 1 down and across.
        // The game's aspect goes with the width here.
        static constexpr f32 kDown[8] = {-1, 1, 0, 0, -1, -1, 1, 1}, kAcross[8] = {0, 0, -1, 1, -1, 1, -1, 1};
        const Vector3f held = QuatRotate(q, {kDown[d.alignment - 1] * ((d.scale * 0.5f) * d.axes.y),
                                             kAcross[d.alignment - 1] * (((d.scale * d.aspect) * 0.5f) * d.axes.x), 0.0f});
        p = {p.x - held.x, p.y - held.y, p.z - held.z};
    }

    // World to box: the look along Z from the particle, then the size. The
    // width comes off the cut height, so a cut one draws its map smaller.
    const auto twice = [](f32 v) { return v + v; };
    const Vector3f out{twice(q.w * q.y + q.x * q.z), twice(q.z * q.y - q.x * q.w),
                       twice(q.x * -q.x - q.y * q.y) + 1.0f};
    const Vector3f downward{twice(-q.y * q.y - q.z * q.z) + 1.0f, twice(q.w * q.z + q.x * q.y),
                            twice(q.x * q.z - q.w * q.y)};
    const f32 reach = 1.0f / (d.depth - kNear);
    Mat4 size{};
    size[0] = twice(1.0f / ((((1.0f / d.axes.y) / d.aspect) * d.axes.x) * down));
    size[5] = twice(1.0f / down);
    size[10] = -reach;
    size[14] = reach * -kNear;
    size[15] = 1.0f;
    const Mat4 box = Mul(LookAlong(p, out, downward), size);
    for (usize i = 0; i < 16; ++i)
        r.boxFromWorld.data[i / 4][i % 4] = box[i];

    r.color = LinearColor(d.color[0], d.color[1], d.color[2], d.color[3]);
    r.colorAux = LinearColor(d.aux, d.aux, d.aux, d.aux);
    r.values = {d.values[0], d.values[1], d.values[2], d.values[3]};
    for (auto& set : r.uv)
        set[0] = set[4] = 1.0f;
    r.frames = {d.frames[0], d.frames[1], 0.0f, 0.0f};

    // The box itself: the size, then the turn and the place.
    const std::array<f32, 9> a = QuatToBasis(q);
    const Mat4 half{down * 0.5f, 0, 0, 0, 0, across * 0.5f, 0, 0, 0, 0, d.depth, 0, 0, 0, 0, 1};
    const Mat4 w = Mul(half, {a[0], a[1], a[2], 0, a[3], a[4], a[5], 0, a[6], a[7], a[8], 0, p.x, p.y, p.z, 1});
    const std::array<f32, 9> inv = Inverse({w[0], w[1], w[2], w[4], w[5], w[6], w[8], w[9], w[10]});
    for (usize i = 0; i < 3; ++i) {
        r.world[i] = {w[i], w[4 + i], w[8 + i], w[12 + i]};
        r.inverse[i] = {inv[3 * i], inv[3 * i + 1], inv[3 * i + 2], 0.0f};
    }
    return r;
}

i32 Emitter::BuildDecals(const Matrix44f& view, std::vector<D4GameDecal>& out) const {
    const EmitterDesc& d = *desc_;
    const Vector3f camRight{view.data[0][0], view.data[1][0], view.data[2][0]};
    const Vector3f camUp{view.data[0][1], view.data[1][1], view.data[2][1]};
    const Vector3f camFwd{-view.data[0][2], -view.data[1][2], -view.data[2][2]};
    const FacingView facingView = MakeFacingView(camRight, camUp, camFwd);
    const bool actorFrame = FacingActorFrame(d);
    const usize textures = std::min(d.texAnims.size(), kMaxTexAnims);
    const TexAnim* primary = primaryTex_ >= 0 ? &d.texAnims[static_cast<usize>(primaryTex_)] : nullptr;
    const bool crossFade =
        primary && (gameSets_.flipbook[0] == primaryTex_ || gameSets_.flipbook[1] == primaryTex_);
    const usize before = out.size();
    for (const Particle& p : particles_) {
        if (out.size() >= kMaxDecals)
            break;
        // The billboard's: a decal whose alpha's byte is 0 is not built.
        if (p.alpha < 0.000001f)
            continue;
        const u8 alpha =
            p.alpha >= 0.999999f ? 255 : static_cast<u8>(static_cast<i32>(std::nearbyint(p.alpha * 255.0f)));
        if (alpha == 0)
            continue;
        FacingInput fi;
        fi.actor = actorFrame;
        fi.sysPos = pos_;
        fi.spin = p.orient2;
        fi.a = p.disp;
        fi.b = p.dir;
        fi.quat = p.birthQuat;
        fi.normal = p.surfaceNormal;
        fi.pos = p.pos;
        DecalRecord r;
        r.pos = p.pos;
        // Its own facing alone: a decal blends no secondary one.
        r.frame = ApplyFacing(d.facing, fi, facingView);
        r.roll = p.roll;
        r.scale = p.scale;
        r.axes = {p.axisScale.x, p.axisScale.y};
        r.depth = d.decalDepth;
        r.alignment = d.alignment;
        r.color = {p.color[0], p.color[1], p.color[2], alpha};
        r.aux = static_cast<u8>(static_cast<i32>(std::nearbyint(p.alphaAux * 255.0f)));
        r.values = {p.intensity, p.distortion, p.extra6, p.unitU};
        for (usize f = 0; f < 2; ++f)
            if (const i32 t = gameSets_.flipbook[f]; t >= 0)
                r.frames[f] = p.tex[static_cast<usize>(t)].frame;
        if (primary) {
            const TexAnimState& state = p.tex[static_cast<usize>(primaryTex_)];
            TexFrame frame;
            r.aspect = BillboardHalfSize(2.0f, 1.0f, 1.0f, primary, &state, frame).y;
            r.trim = DecalTrim(*primary, state, crossFade);
        }
        // No box, as one of no size has none.
        if (!(r.scale * r.axes.x * r.trim.x > 0.0f && r.scale * r.aspect * r.axes.y * r.trim.y > 0.0f &&
              r.depth > kNear))
            continue;
        D4GameDecal decal = MakeDecal(r);
        const EvalCtx tc = TexCtx(p);
        for (usize k = 0; k < textures; ++k) {
            const i32 set = gameSets_.set[k];
            if (set < 0 || static_cast<usize>(set) >= std::size(decal.uv) || !d.texAnims[k].bound)
                continue;
            const std::array<f32, 6> rows = TexAnimRows(d.texAnims[k], p.tex[k], &tc);
            std::copy(rows.begin(), rows.end(), decal.uv[set]);
        }
        out.push_back(decal);
    }
    return static_cast<i32>(out.size() - before);
}

} // namespace whiteout::flakes::renderer::particle::d4

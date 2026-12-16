// The billboard builder (`sub_140FEC5E0` and `ParticleBillboard_*`): camera
// offset, pixel clamp, half size, alignment, facing, roll, UVs, colour. The frame is the facing's quat
// (d4_facing.cpp), and the corners are placed as the particle program places
// them off it.
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/particle/output/particle_draw.h"
#include "renderer/particle/output/particle_geometry.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

// `ParticleBillboard_BuildQuad`'s TEXCOORD8: each component trunc(q * 127.99)
// within [-128, 127], read back as SNORM.
Quat Snorm8(const Quat& q) {
    const auto k = [](f32 v) {
        f32 x = v * 127.99f;
        x = x >= -128.0f ? (x < 127.0f ? x : 127.0f) : -128.0f;
        return std::max(static_cast<f32>(static_cast<i32>(x)) / 127.0f, -1.0f);
    };
    return {k(q.x), k(q.y), k(q.z), k(q.w)};
}

// The particle program's corner: @p l, in the quad's XY plane, turned by @p q
// as the program does, the quat unnormalised.
Vector3f Place(const Quat& q, const Vector3f& at, const Vector2f& l) {
    const f32 a = q.w * l.x - q.z * l.y, b = q.z * l.x + q.w * l.y;
    const f32 c = q.x * l.y - q.y * l.x, e = q.x * l.x + q.y * l.y;
    return {(((at.x - b * q.z) + c * q.y) + e * q.x) + a * q.w, (((at.y - c * q.x) + a * q.z) + e * q.y) + b * q.w,
            (((at.z - a * q.y) + b * q.x) + e * q.z) + c * q.w};
}

Vector3f Unit(const Vector3f& v, const Vector3f& fallback) {
    const f32 l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (l <= 0.000001f)
        return fallback;
    return {v.x / l, v.y / l, v.z / l};
}

// `ParticleBillboard_AlignmentOffset`: the quad's centre moved to an edge or a corner.
Vector2f AlignmentOffset(i32 alignment, f32 hx, f32 hy) {
    switch (alignment) {
    case 1: return {0.0f, -hy};
    case 2: return {0.0f, hy};
    case 3: return {hx, 0.0f};
    case 4: return {-hx, 0.0f};
    case 5: return {hx, -hy};
    case 6: return {-hx, -hy};
    case 7: return {hx, hy};
    case 8: return {-hx, hy};
    default: return {0.0f, 0.0f};
    }
}

// `sub_140C47FA0`: @p p's pixel on a @p w x @p h target and its 1/w, or -1s
// outside the depth range.
Vector3f ScreenPoint(const Matrix44f& m, const Vector3f& p, f32 w, f32 h) {
    const auto& d = m.data;
    const f32 cz = ((p.x * d[0][2] + p.y * d[1][2]) + p.z * d[2][2]) + d[3][2];
    const f32 cw = ((p.y * d[1][3] + p.x * d[0][3]) + p.z * d[2][3]) + d[3][3];
    if (cz < 0.0f || cz > cw)
        return {-1.0f, -1.0f, -1.0f};
    const f32 inv = 1.0f / cw;
    const f32 cy = ((p.x * d[0][1] + p.y * d[1][1]) + p.z * d[2][1]) + d[3][1];
    const f32 cx = ((p.x * d[0][0] + p.y * d[1][0]) + p.z * d[2][0]) + d[3][0];
    return {(w * (cx * inv + 1.0f)) * 0.5f, ((1.0f - cy * inv) * h) * 0.5f, inv};
}

f32 PixelDistance(const Vector3f& a, const Vector3f& b) {
    return std::sqrt(((a.y - b.y) * (a.y - b.y) + (a.x - b.x) * (a.x - b.x)) + (a.z - b.z) * (a.z - b.z));
}

} // namespace

Matrix44f ViewProjection(const Matrix44f& view, const Matrix44f& projection) {
    Matrix44f r{};
    for (i32 i = 0; i < 4; ++i)
        for (i32 j = 0; j < 4; ++j)
            r.data[i][j] = (view.data[i][3] * projection.data[3][j] + view.data[i][2] * projection.data[2][j]) +
                           (view.data[i][0] * projection.data[0][j] + view.data[i][1] * projection.data[1][j]);
    return r;
}

f32 ClampPixelSize(const EmitterDesc& d, f32 size, const Vector3f& axes, const Vector3f& at, const Matrix44f& view,
                   const Matrix44f& viewProj, f32 w, f32 h, f32 units) {
    const f32 s = std::fmin(size * axes.y, size * axes.x);
    if (s < 0.00019999999f)
        return size;
    const f32 minPx = static_cast<f32>(static_cast<i32>(d.minSize));
    const f32 maxPx = static_cast<f32>(static_cast<i32>(d.maxSize));
    const auto& v = view.data;
    const auto pixel = [&](const Vector3f& p) {
        return ScreenPoint(viewProj, {p.x * units, p.y * units, p.z * units}, w, h);
    };
    const Vector3f c = pixel(at);
    const Vector3f a = pixel({s * v[0][0] + at.x, s * v[0][1] + at.y, s * v[0][2] + at.z});
    const Vector3f b = pixel({s * v[1][0] + at.x, s * v[1][1] + at.y, s * v[1][2] + at.z});
    const f32 len = std::fmax(PixelDistance(c, a), PixelDistance(c, b));
    if (len > 0.0f) {
        if (maxPx == 0.0f || len <= maxPx) {
            if (minPx != 0.0f && len < minPx)
                size = size * (minPx / len);
        } else {
            size = size * (maxPx / len);
        }
    }
    return size;
}

Vector3f Emitter::CameraOffset(const Particle& p, const Vector3f& eye, const Vector3f& forward) const {
    const EmitterDesc& d = *desc_;
    if (!(d.caps & kCapCameraOffset))
        return p.pos;
    const f32 off = DrawFloat(d.cameraOffset, 54, p.seed, ParticleCtx(p), 0.0f);
    const Vector3f& a = p.pos;
    if (d.flags & 0x200000u)
        return {a.x - forward.x * off, a.y - forward.y * off, a.z - forward.z * off};
    Vector3f v{eye.x - a.x, eye.y - a.y, eye.z - a.z};
    const f32 l = (v.y * v.y + v.x * v.x) + v.z * v.z;
    if (l > 1.1754944e-35f) {
        const f32 k = 1.0f / std::sqrt(l);
        v = {k * v.x, k * v.y, k * v.z};
    }
    return {v.x * off + a.x, v.y * off + a.y, v.z * off + a.z};
}

EmitterDrawHeader Emitter::DrawHeader() const {
    EmitterDrawHeader h;
    h.priorityPlane = desc_->material.d4Plane;
    h.output = desc_->Meshes() ? ParticleOutput::ChildModel : ParticleOutput::Billboard;
    h.material = &desc_->material;
    return h;
}

i32 Emitter::BuildGeometry(const BuildGeometryInput& in, std::vector<Vertex>& out) const {
    const EmitterDesc& d = *desc_;
    if (!in.worldToView || particles_.empty() || !d.Billboards())
        return 0;
    const Matrix44f& view = *in.worldToView;
    const Vector3f camRight{view.data[0][0], view.data[1][0], view.data[2][0]};
    const Vector3f camUp{view.data[0][1], view.data[1][1], view.data[2][1]};
    const Vector3f camFwd{-view.data[0][2], -view.data[1][2], -view.data[2][2]};
    const FacingView facingView = MakeFacingView(camRight, camUp, camFwd);
    const bool actorFrame = FacingActorFrame(d);
    const bool blend = d.secondaryFacing != 20 && d.secondaryFacing != d.facing;
    // `sub_140FEC5E0`: the program takes the camera's quat (cb0[57]) for a
    // camera-facing quad, else the vertex's.
    const bool ownQuat = (d.caps & kCapOrientation) != 0 || (d.facing != 0 && d.facing != 8) ||
                         (d.facing == 0 && d.secondaryFacing != 0 && d.secondaryFacing != 20);

    static constexpr f32 kCorner[4][2] = {{-1, 1}, {-1, -1}, {1, 1}, {1, -1}};
    // Each corner's in `sub_140FEA910`'s order: its UVs (0,0), (0,1), (1,0), (1,1).
    static constexpr usize kUvCorner[4] = {3, 1, 2, 0};
    static constexpr i32 kWind[6] = {0, 1, 2, 3, 2, 1};
    // The program's quad: four triangles around the centre (4), as the index
    // buffer `sub_140EE3140` fills holds them, in these corners' order.
    static constexpr i32 kFan[12] = {4, 1, 3, 4, 3, 2, 4, 2, 0, 4, 0, 1};
    const TexAnim noAnim;
    const TexAnimState noState;
    const i32 before = static_cast<i32>(in.d4 ? in.d4->size() : out.size());
    // Renderer units per metre: the simulation runs in the game's.
    const f32 units = UnitScale();
    // The eye in metres: the view's translation turned back.
    const f32 tx = view.data[3][0], ty = view.data[3][1], tz = view.data[3][2];
    const f32 toMetres = units > 0.0f ? 1.0f / units : 0.0f;
    const Vector3f eye{(tz * camFwd.x - tx * camRight.x - ty * camUp.x) * toMetres,
                       (tz * camFwd.y - tx * camRight.y - ty * camUp.y) * toMetres,
                       (tz * camFwd.z - tx * camRight.z - ty * camUp.z) * toMetres};
    const bool clampPixels = (d.minSize || d.maxSize) && in.viewToClip && in.targetWidth > 0 &&
                             in.targetHeight > 0 && units > 0.0f;
    const Matrix44f viewProj = clampPixels ? ViewProjection(view, *in.viewToClip) : Matrix44f{};

    for (const Particle& p : particles_) {
        const f32 a = p.alpha * (p.color[3] / 255.0f);
        // `ParticleBillboard_BuildQuad`: the program's vertex takes the alpha's
        // byte for the colour's own, and a quad whose byte is 0 is not built.
        u8 alphaByte = 255;
        if (in.d4) {
            if (p.alpha < 0.000001f)
                continue;
            if (p.alpha < 0.999999f)
                alphaByte = static_cast<u8>(static_cast<i32>(std::nearbyint(p.alpha * 255.0f)));
            if (alphaByte == 0)
                continue;
        } else if (a <= 0.0f) {
            continue;
        }
        const Vector3f at = CameraOffset(p, eye, camFwd);
        const f32 scale = clampPixels ? ClampPixelSize(d, p.scale, p.axisScale, at, view, viewProj,
                                                       static_cast<f32>(in.targetWidth),
                                                       static_cast<f32>(in.targetHeight), units)
                                      : p.scale;
        // The primary texture's frame is also the one its UVs span.
        TexFrame primary;
        const bool hasPrimary = primaryTex_ >= 0;
        const Vector2f h = BillboardHalfSize(
            scale, p.axisScale.x, p.axisScale.y, hasPrimary ? &d.texAnims[static_cast<usize>(primaryTex_)] : nullptr,
            hasPrimary ? &p.tex[static_cast<usize>(primaryTex_)] : nullptr, primary);
        const f32 hx = h.x, hy = h.y;
        const EvalCtx tc = TexCtx(p);
        const QuadUv plain = TexAnimUv(noAnim, noState, TexFrame{}, p.flipU, p.flipV);
        const QuadUv uv = uvTex_ >= 0 ? TexAnimUv(d.texAnims[static_cast<usize>(uvTex_)],
                                                  p.tex[static_cast<usize>(uvTex_)],
                                                  uvTex_ == primaryTex_ ? primary : TexFrame{}, p.flipU, p.flipV, &tc)
                                      : plain;

        // `sub_140FEC1F0`: the facing's frame, blended toward the secondary
        // facing's; the quad lies in its XY plane, facing +Z.
        Quat frame = facingView.quad;
        if (ownQuat) {
            FacingInput fi;
            fi.actor = actorFrame;
            fi.sysPos = pos_;
            fi.spin = p.orient2;
            fi.a = p.disp;
            fi.b = p.dir;
            fi.quat = p.birthQuat;
            fi.normal = p.surfaceNormal;
            fi.pos = p.pos;
            frame = ApplyFacing(d.facing, fi, facingView);
            if (blend)
                frame = QuatSlerp(ApplyFacing(d.secondaryFacing, fi, facingView), frame, d.blendPercentage);
            frame = Snorm8(frame);
        }
        // The program's roll: frame·(0, 0, sin h, cos h) at h = -roll / 2.
        const f32 rs = std::sin(p.roll * -0.5f), rc = std::cos(p.roll * -0.5f);
        const Quat fr{rc * frame.x + rs * frame.y, rc * frame.y - rs * frame.x, rc * frame.z + rs * frame.w,
                      rc * frame.w - rs * frame.z};
        const Vector2f off = AlignmentOffset(d.alignment, hx, hy);
        Vector3f corner[4];
        for (i32 c = 0; c < 4; ++c)
            corner[c] = Place(fr, at, {kCorner[c][0] * hx + off.x, kCorner[c][1] * hy + off.y});
        // The vertex program's normal: the frame's Z, leaning out along the
        // corner's offset (before the alignment's) by the bend, in its order.
        // The centre's offset is 0, so its normal is the Z.
        const f32 x = fr.x, y = fr.y, z = fr.z, w = fr.w;
        const Vector3f zAxis{(x * z + w * y) * 2.0f, (y * z - w * x) * 2.0f, 1.0f - (x * x + y * y) * 2.0f};
        Vector3f normal[5];
        for (i32 c = 0; c < 5; ++c) {
            const f32 px = c < 4 ? kCorner[c][0] * hx : 0.0f, py = c < 4 ? kCorner[c][1] * hy : 0.0f;
            const f32 s0 = w * px - z * py, s1 = z * px + w * py, s2 = x * py - y * px, s3 = x * px + y * py;
            const f32 rx = ((s2 * y - s1 * z) + s3 * x) + s0 * w;
            const f32 ry = ((s0 * z - s2 * x) + s3 * y) + s1 * w;
            const f32 rz = ((s1 * x - s0 * y) + s3 * z) + s2 * w;
            const f32 k = (1.0f / (std::sqrt((rx * rx + ry * ry) + rz * rz) + 1.0f)) * d.normalBend;
            normal[c] = Unit({k * rx + zAxis.x, k * ry + zAxis.y, k * rz + zAxis.z}, {0, 0, 1});
        }
        if (in.d4) {
            // One UV set a map, each off its own texture animation, the
            // primary's frame spanning its own (`ParticleBillboard_EmitVertices`).
            QuadUv sets[kProgramSlots.size()];
            for (usize k = 0; k < kProgramSlots.size(); ++k) {
                const i32 t = mapTex_[k];
                sets[k] = t >= 0 && d.texAnims[static_cast<usize>(t)].bound
                              ? TexAnimUv(d.texAnims[static_cast<usize>(t)], p.tex[static_cast<usize>(t)],
                                          t == primaryTex_ ? primary : TexFrame{}, p.flipU, p.flipV, &tc)
                              : plain;
            }
            // `Particle_Update`'s COLOR1 byte: the auxiliary alpha [inferred:
            // the spawn's own factor, P+332, 1].
            const u8 aux = static_cast<u8>(static_cast<i32>(std::nearbyint(p.alphaAux * 255.0f)));
            // `sParticleBillboardGenerateVertexData`'s five: the corners, then the centre.
            const Vector3f centre = Place(fr, at, {off.x, off.y});
            D4ParticleVertex q[5];
            for (i32 c = 0; c < 5; ++c) {
                const Vector3f& at3 = c < 4 ? corner[c] : centre;
                q[c].position = {at3.x * units, at3.y * units, at3.z * units};
                q[c].normal = normal[c];
                q[c].color = {p.color[0] / 255.0f, p.color[1] / 255.0f, p.color[2] / 255.0f, alphaByte / 255.0f};
                f32 uvs[12];
                for (usize k = 0; k < kProgramSlots.size(); ++k) {
                    const Vector2f& r = c < 4 ? sets[k].corner[kUvCorner[c]] : sets[k].centre;
                    uvs[k * 2] = VertexHalf(r.x);
                    uvs[k * 2 + 1] = VertexHalf(r.y);
                }
                for (u32 s = 0; s < 3; ++s)
                    q[c].uv[s] = {uvs[s * 4], uvs[s * 4 + 1], uvs[s * 4 + 2], uvs[s * 4 + 3]};
                q[c].extra = {p.intensity, p.distortion, p.extra6, p.unitU};
                q[c].dissolve = aux / 255.0f;
            }
            for (const i32 c : kFan)
                in.d4->push_back(q[c]);
            continue;
        }
        const Vector4f color{p.color[0] / 255.0f * p.intensity, p.color[1] / 255.0f * p.intensity,
                             p.color[2] / 255.0f * p.intensity, a};

        Vertex v[4];
        for (i32 c = 0; c < 4; ++c) {
            v[c].position = {corner[c].x * units, corner[c].y * units, corner[c].z * units};
            v[c].normal = normal[c];
            v[c].color = color;
            v[c].uv = uv.corner[kUvCorner[c]];
        }
        for (const i32 c : kWind)
            out.push_back(v[c]);
    }
    return static_cast<i32>(in.d4 ? in.d4->size() : out.size()) - before;
}

} // namespace whiteout::flakes::renderer::particle::d4

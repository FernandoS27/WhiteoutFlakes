// The billboard builder (`sub_140FEC5E0` and `ParticleBillboard_*`): half
// size, alignment, facing, roll, UVs, colour. The frame is the facing's quat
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

} // namespace

EmitterDrawHeader Emitter::DrawHeader() const {
    EmitterDrawHeader h;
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
    const TexAnim noAnim;
    const TexAnimState noState;
    const i32 before = static_cast<i32>(in.d4 ? in.d4->size() : out.size());
    // Renderer units per metre: the simulation runs in the game's.
    const f32 units = UnitScale();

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
        // The primary texture's frame is also the one its UVs span.
        TexFrame primary;
        const bool hasPrimary = primaryTex_ >= 0;
        const Vector2f h = BillboardHalfSize(
            p.scale, p.axisScale.x, p.axisScale.y, hasPrimary ? &d.texAnims[static_cast<usize>(primaryTex_)] : nullptr,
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
            corner[c] = Place(fr, p.pos, {kCorner[c][0] * hx + off.x, kCorner[c][1] * hy + off.y});
        const Vector3f normal = Unit({2.0f * (fr.x * fr.z + fr.w * fr.y), 2.0f * (fr.y * fr.z - fr.w * fr.x),
                                      1.0f - 2.0f * (fr.x * fr.x + fr.y * fr.y)},
                                     {0, 0, 1});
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
            D4ParticleVertex q[4];
            for (i32 c = 0; c < 4; ++c) {
                q[c].position = {corner[c].x * units, corner[c].y * units, corner[c].z * units};
                q[c].normal = normal;
                q[c].color = {p.color[0] / 255.0f, p.color[1] / 255.0f, p.color[2] / 255.0f, alphaByte / 255.0f};
                f32 uvs[12];
                for (usize k = 0; k < kProgramSlots.size(); ++k) {
                    const Vector2f& r = sets[k].corner[kUvCorner[c]];
                    uvs[k * 2] = VertexHalf(r.x);
                    uvs[k * 2 + 1] = VertexHalf(r.y);
                }
                for (u32 s = 0; s < 3; ++s)
                    q[c].uv[s] = {uvs[s * 4], uvs[s * 4 + 1], uvs[s * 4 + 2], uvs[s * 4 + 3]};
                q[c].extra = {p.intensity, p.distortion, p.extra6, p.unitU};
                q[c].dissolve = aux / 255.0f;
            }
            for (const i32 c : kWind)
                in.d4->push_back(q[c]);
            continue;
        }
        const Vector4f color{p.color[0] / 255.0f * p.intensity, p.color[1] / 255.0f * p.intensity,
                             p.color[2] / 255.0f * p.intensity, a};

        Vertex v[4];
        for (i32 c = 0; c < 4; ++c) {
            v[c].position = {corner[c].x * units, corner[c].y * units, corner[c].z * units};
            v[c].normal = normal;
            v[c].color = color;
            v[c].uv = uv.corner[kUvCorner[c]];
        }
        for (const i32 c : kWind)
            out.push_back(v[c]);
    }
    return static_cast<i32>(in.d4 ? in.d4->size() : out.size()) - before;
}

} // namespace whiteout::flakes::renderer::particle::d4

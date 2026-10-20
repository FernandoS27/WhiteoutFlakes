#include "renderer/particle/d3/d3_emitter.h"

#include "io/d3/d3_sno_cache.h"
#include "renderer/particle/d3/d3_orientation.h"
#include "renderer/particle/output/particle_draw.h"
#include "renderer/particle/output/particle_geometry.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::particle::d3 {

namespace {

/// @brief `ch5 * ch35` as the byte the draw is gated on
///        (`Particle_PrepareDrawFrame` @0x71000BCC48); a zero byte skips the
///        quad. An opacity, not an extent. See §28.2.
u8 D3OpacityByte(f32 s) {
    // `FADD 2^23; AND 0x7FFFFF` (@0x71000BCE3C): round half to even, so below
    // 1/510 the byte is 0 and the quad is skipped.
    const f32 v = s * 255.0f;
    if (!(v > 0.0f))
        return 0;
    return static_cast<u8>(std::min(std::nearbyint(v), 255.0f));
}

/// One POSITIONAL uv set and the base RECTANGLE its coordinates are built over:
/// stage 0's sheet tile, read before the uv mode; the unit square for any later
/// stage (see D3UvXform::atlasScale) and for a set with no layer (§27.1, §30.8).
struct UvSet {
    const MaterialLayer* layer = nullptr;
    f32 extU = 1.0f;
    f32 extV = 1.0f;
};

/// What the material fixes for every quad of the emitter.
struct QuadSheet {
    UvSet sets[MaterialDesc::kMaxLayers];
    /// A non-square tile makes a non-square quad: the engine divides the frame's
    /// V extent in PIXELS by its U extent in pixels and scales the quad's
    /// vertical half-extent by it. Same sheet as the base rectangle — stage 0's.
    /// Square tiles, which is most of the corpus, leave this at 1.
    f32 atlasAspect = 1.0f;
};

QuadSheet SheetFor(const MaterialDesc& m) {
    QuadSheet q;
    UvSet* const sets = q.sets;
    for (u32 s = 0; s < MaterialDesc::kMaxLayers; ++s) {
        if (m.setLayer[s] < 0)
            continue;
        sets[s].layer = &m.layers[static_cast<usize>(m.setLayer[s])];
        if (s == 0 && sets[s].layer->atlas) {
            const Vector2f tile = sets[s].layer->atlas->TileSize();
            sets[s].extU = tile.x;
            sets[s].extV = tile.y;
        }
    }
    if (sets[0].layer && sets[0].layer->atlas && sets[0].layer->atlas->width > 0 &&
        sets[0].layer->atlas->height > 0) {
        const f32 wpx = sets[0].extU * static_cast<f32>(sets[0].layer->atlas->width);
        const f32 hpx = sets[0].extV * static_cast<f32>(sets[0].layer->atlas->height);
        if (wpx > kEpsilon && hpx > kEpsilon)
            q.atlasAspect = hpx / wpx;
    }
    return q;
}

/// The quad's right and up for one particle: `Particle_BuildOrientationBasis`
/// read out as a right/up pair (d3_orientation.h). A mode that writes nothing, or
/// a degenerate frame, leaves the spun birth seat standing (G-D3P-11/12, §30.8).
void QuadAxes(const EmitterDesc& d, const ParticleState& st, const Vector3f& fromSystem,
              const Vector3f& camForward, Vector3f& right, Vector3f& up, Quaternion& seat) {
    right = st.orientation.rotate_vector(kWorldX);
    up = st.orientation.rotate_vector(kWorldY);
    if (QuadFrame frame; BuildQuadFrame(d.renderMode,
                                       {camForward, st.axis, st.axisUnit, fromSystem,
                                        st.groundNormal, st.birthEmitterQuat},
                                       frame)) {
        right = frame.right;
        up = frame.up;
    }
    // The orientation the retail vertex packs, before the roll its program
    // applies itself.
    seat = QuatFromBasisRows(right, up, FrameCross(right, up));

    // Roll spins the quad in its own plane.
    if (st.rollAngle != 0.0f) {
        const f32 c = std::cos(st.rollAngle), s = std::sin(st.rollAngle);
        const Vector3f r2{right.x * c + up.x * s, right.y * c + up.y * s, right.z * c + up.z * s};
        const Vector3f u2{up.x * c - right.x * s, up.y * c - right.y * s, up.z * c - right.z * s};
        right = r2;
        up = u2;
    }
}

/// This particle's four texcoord transforms, one per set. Everything that
/// varies is read out of the particle's own UV state, which is the whole reason
/// these are baked per vertex rather than uploaded per draw: the scroll phase
/// and its rate were drawn at emit, the rotation has been accumulating since,
/// and each set walks its own flip-book.
void LayerAffines(const QuadSheet& sheet, const ParticleState& st,
                  f32 aff[MaterialDesc::kMaxLayers][6]) {
    for (u32 s = 0; s < MaterialDesc::kMaxLayers; ++s) {
        f32(&a)[6] = aff[s];
        a[0] = 1.0f; a[1] = 0.0f; a[2] = 0.0f;
        a[3] = 0.0f; a[4] = 1.0f; a[5] = 0.0f;
        const MaterialLayer* L = sheet.sets[s].layer;
        if (!L)
            continue;
        if (L->uv.mode == ::whiteout::flakes::io::D3UvMode::Anim2D) {
            // `MatTex_BuildUvAffine2x3` case 3: a translation to frame k's
            // origin, plus frame ZERO's far corner as a scale when the entry
            // asks. Never frame k's corner — only the origin varies.
            if (L->atlas && !L->atlas->frames.empty()) {
                const auto& frames = L->atlas->frames;
                const i32 k = std::clamp(static_cast<i32>(st.uv[s].cursor), 0,
                                         static_cast<i32>(frames.size()) - 1);
                a[2] = frames[static_cast<usize>(k)].x;
                a[5] = frames[static_cast<usize>(k)].y;
                if (L->uv.atlasScale) {
                    a[0] = frames[0].z;
                    a[4] = frames[0].w;
                }
            }
        } else {
            ::whiteout::flakes::io::D3UvAffineAt(L->uv, st.uv[s].u, st.uv[s].v, st.uv[s].rot, a);
        }
        // Fold the base rectangle in, so the quad's own coordinates stay the
        // unit square and the corner below is one multiply-add.
        a[0] *= sheet.sets[s].extU;
        a[3] *= sheet.sets[s].extU;
        a[1] *= sheet.sets[s].extV;
        a[4] *= sheet.sets[s].extV;
    }
}

u8 UnitByte(f32 v) {
    return static_cast<u8>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

/// A uv as the retail vertex's UBYTE4 pair: 8.8 fixed point of `(uv + 64) * 2`.
void PackRetailUv(const Vector2f& uv, u8 (&out)[4]) {
    const auto fixed = [](f32 v) {
        return static_cast<u32>(std::clamp((v + 64.0f) * 512.0f, 0.0f, 65535.0f));
    };
    const u32 u = fixed(uv.x), v = fixed(uv.y);
    out[0] = static_cast<u8>(u & 0xFF);
    out[1] = static_cast<u8>(u >> 8);
    out[2] = static_cast<u8>(v & 0xFF);
    out[3] = static_cast<u8>(v >> 8);
}

} // namespace

// ---------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------

i32 Emitter::BuildGeometry(const BuildGeometryInput& in, std::vector<Vertex>& out) const {
    if (!in.worldToView || Pool().AliveCount() == 0)
        return 0;

    const Matrix44f& view = *in.worldToView;
    // What `Particle_PrepareDrawFrame` hands the frame builder as its last
    // argument: `view+0x28C`, the same vector the particle draw list sorts on.
    const Vector3f camForward{-view.data[0][2], -view.data[1][2], -view.data[2][2]};
    const Vector3f sysPos = WorldPosition();

    const EmitterDesc& d = *d3desc_;
    const i32 before = static_cast<i32>(out.size());
    // Nothing in the D3 particle program reads a normal (the family is unlit),
    // so this slot of the stream is dead weight. History: §30.8.
    Vector3f normal{0.0f, 0.0f, 1.0f};
    const QuadSheet sheet = SheetFor(d.d3mat);
    // Renderer units per `.prt` unit. Positions are already in renderer units;
    // the size channels and the wind spring's offset are not.
    const f32 u = UnitScale();

    // The quad's corner signs and its UVs, matching the WC3/WoW builder so the
    // two streams stay interchangeable at the dispatcher.
    static constexpr f32 kCorner[4][2] = {{-1, 1}, {-1, -1}, {1, 1}, {1, -1}};
    static constexpr f32 kUV[4][2] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};

    // Weather draws its box once per visible cell, offset by the cell's corner
    // (`ParticleRender_DrawSystem` S:0x71000B6120); everything else once.
    std::vector<Vector3f> cells;
    if (d.systemType == SystemType::Weather || d.systemType == SystemType::WorldAnchored)
        cells = WeatherCells();
    else
        cells.push_back({0, 0, 0});

    for (const Vector3f& cell : cells)
    for (usize i = 0; i < Pool().AliveCount(); ++i) {
        const u32 idx = Pool().AliveAt(i);
        const Particle2& p = Pool()[idx];
        const ParticleState& st = states_[idx];

        const Vector3f pos{p.position.x + cell.x, p.position.y + cell.y, p.position.z + cell.z};
        // The sway offset BENDS the quad: only the two +v corners take it
        // (G-D3P-12, §21.3), so foliage leans from a base that stays put.
        Vector3f sway{0, 0, 0};
        if (UsesWindSpring(d.systemType))
            sway = {st.swayOffset.x * u, st.swayOffset.y * u, 0.0f};

        Vector3f right, up;
        Quaternion seat;
        QuadAxes(d, st, {pos.x - sysPos.x, pos.y - sysPos.y, pos.z - sysPos.z}, camForward,
                 right, up, seat);

        // Width is `particle+0xD4` alone (drawDesc+4 @0x71000BCD60, halved
        // @0x71000BC4C4); height is that half-width through the sheet aspect,
        // then ch2 (`v55 = (v11 * v23) * drawDesc[2]` @0x71000BC4E4). §28.3, §29.2.
        const f32 half = st.size * 0.5f * u;
        if (!(half > 0.0f))
            continue;
        // Types 7 and 8 fade out between 80 and 85 units from the hero
        // (`Particle_PrepareDrawFrame` @0x71000BCBB0); the view's focus stands
        // in for the hero here.
        f32 opacity = st.opacity;
        if (d.systemType == SystemType::StaticClutter || d.systemType == SystemType::WindClutter) {
            const f32 inv = 1.0f / u;
            const f32 dx = (focus_.x - pos.x) * inv, dy = (focus_.y - pos.y) * inv,
                      dz = (focus_.z - pos.z) * inv;
            const f32 d2 = dx * dx + dy * dy + dz * dz;
            const f32 fade = d2 > 7225.0f ? 0.0f
                                          : (d2 <= 6400.0f ? 1.0f : 1.0f + (std::sqrt(d2) - 80.0f) / -5.0f);
            opacity *= fade;
        }
        const u8 op = D3OpacityByte(opacity);
        if (op == 0)
            continue;
        const f32 halfV = half * sheet.atlasAspect * st.heightRatio;

        f32 aff[MaterialDesc::kMaxLayers][6];
        LayerAffines(sheet, st, aff);

        // Straight colour, not premultiplied: the pass's own blend applies alpha
        // (§17.1). The alpha is the opacity byte ALONE — `arColorPath`'s alpha
        // lane is overwritten @0x71000BCCAC, and ch6 rides COLOR1 (§29.5).
        Vector4f vcol = st.color;
        vcol.w = static_cast<f32>(op) * (1.0f / 255.0f);
        // Bit 16 tints by the ground's colour, black with no scene.
        if (d.Has(PrtFlag::GroundTint))
            vcol = {0.0f, 0.0f, 0.0f, vcol.w};

        Vertex v[4];
        Vector2f tc[4][MaterialDesc::kMaxLayers];
        for (i32 c = 0; c < 4; ++c) {
            const f32 sx = kCorner[c][0] * half;
            const f32 sy = kCorner[c][1] * halfV;
            const Vector3f base = kCorner[c][1] > 0.0f ? Vector3f{pos.x + sway.x, pos.y + sway.y,
                                                                 pos.z + sway.z}
                                                       : pos;
            v[c].position = {base.x + right.x * sx + up.x * sy, base.y + right.y * sx + up.y * sy,
                             base.z + right.z * sx + up.z * sy};
            v[c].normal = normal;
            v[c].color = vcol;
            v[c].uv = {kUV[c][0], kUV[c][1]};
            for (u32 s = 0; s < MaterialDesc::kMaxLayers; ++s) {
                const f32* a = aff[s];
                tc[c][s] = {a[0] * kUV[c][0] + a[1] * kUV[c][1] + a[2],
                            a[3] * kUV[c][0] + a[4] * kUV[c][1] + a[5]};
            }
        }
        static constexpr i32 kWind[6] = {0, 1, 2, 3, 2, 1};
        for (const i32 c : kWind)
            out.push_back(v[c]);
        if (in.d3) {
            for (const i32 c : kWind) {
                in.d3->uv01.push_back({tc[c][0].x, tc[c][0].y, tc[c][1].x, tc[c][1].y});
                in.d3->uv23.push_back({tc[c][2].x, tc[c][2].y, tc[c][3].x, tc[c][3].y});
            }
            for (i32 c = 0; c < 6; ++c)
                in.d3->color1.push_back(st.dissolve);

            // Retail's vertex: the corner unrotated, its program orienting it
            // (by this seat or the camera's), spinning it by the roll and
            // folding it as the system asks.
            const u8 qb[4] = {static_cast<u8>((seat.x * 0.5f + 0.5f) * 255.99f),
                              static_cast<u8>((seat.y * 0.5f + 0.5f) * 255.99f),
                              static_cast<u8>((seat.z * 0.5f + 0.5f) * 255.99f),
                              static_cast<u8>((seat.w * 0.5f + 0.5f) * 255.99f)};
            const u8 dissolve = UnitByte(st.dissolve);
            particle::D3RetailParticleVertex rv[4];
            for (i32 c = 0; c < 4; ++c) {
                particle::D3RetailParticleVertex& r = rv[c];
                r.corner = {kCorner[c][0] * half, kCorner[c][1] * halfV, 0.0f};
                r.color0[0] = UnitByte(vcol.x);
                r.color0[1] = UnitByte(vcol.y);
                r.color0[2] = UnitByte(vcol.z);
                r.color0[3] = op;
                for (u8& b : r.color1)
                    b = dissolve;
                for (u32 s = 0; s < MaterialDesc::kMaxLayers; ++s)
                    PackRetailUv(tc[c][s], r.uv[s]);
                for (i32 k = 0; k < 4; ++k)
                    r.orientation[k] = qb[k];
                const bool far = kCorner[c][1] > 0.0f;
                r.centre = {pos.x + (far ? sway.x : 0.0f), pos.y + (far ? sway.y : 0.0f),
                            pos.z + (far ? sway.z : 0.0f), st.rollAngle};
            }
            for (const i32 c : kWind)
                in.d3->retail.push_back(rv[c]);
        }
    }

    return static_cast<i32>(out.size()) - before;
}

} // namespace whiteout::flakes::renderer::particle::d3

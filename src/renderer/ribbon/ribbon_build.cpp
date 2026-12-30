// BUILD — every path that turns elements into triangles.
//
// Three centrelines reach the same cross-section expander: the WC3 baked
// top/bot pair (which bypasses it entirely, being its own two-corner strip),
// the SC2 trail, and the SC2 spline. The section math (Ribbon.fx §4.1/§4.7)
// is written once and the two SC2 paths differ only in how the centreline was
// produced.

#include "renderer/ribbon/ribbon_emitter.h"

#include "constants.h"
#include "renderer/core/tonemap_math.h"
#include "renderer/sc2/sc2_element.h"
#include "renderer/sc2/sc2_element_math.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace whiteout::flakes::renderer::ribbon {

namespace {

namespace vs = whiteout::flakes::renderer::sc2::vs;

/// One centreline sample ready to expand: world position, the frame inputs, and
/// the interpolated per-vertex values. Both the time/length and spline BUILD
/// paths fill a list of these and hand it to EmitSc2Strip, so the cross-section
/// math (Ribbon.fx §4.1/§4.7) lives once regardless of how the centreline was
/// produced.
struct StripNode {
    Vector3f pos, tangent, up;
    f32 size, twist, v;
    Vector4f color;
    /// A Heroes strip's V for UV 2 and for UV 3.
    bool heroes = false;
    Vector2f heroesV{0, 0};
};

/// The three-stop keys one node interpolates. A trail samples them off its
/// element; a spline has no elements and samples the emitter's own, with the
/// size wave already folded in -- which is why this is a parameter rather than
/// something the sampler digs out for itself.
struct Sc2Keys {
    Vector3f size3{0, 0, 0};
    Vector4f color3[ColorStop::kCount] = {{1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}};
    Vector3f rotation3{0, 0, 0};
};

struct Sc2Attributes {
    f32 twist = 0;
    f32 size = 0;
    Vector4f color{1, 1, 1, 1};
};

/// Twist, size and colour at @p fAge -- the four `Ribbon.fx` interpolator calls
/// both BUILD paths make, with identical argument shapes. @p sizeScale is the
/// halving the path owes: a trail was halved once by the head writer and halves
/// again here, a spline has no head writer and halves twice (RE 4, A7).
Sc2Attributes Sc2SampleAttributes(f32 fAge, const Sc2Keys& k, const RibbonDesc::Sc2& s,
                                  f32 sizeScale) {
    Sc2Attributes a;
    a.twist = vs::TwistAngle(fAge, k.rotation3.x, k.rotation3.y, k.rotation3.z,
                             s.RotationMidTime());
    const f32 fSize = vs::InterpolateValue(fAge, k.size3.x, k.size3.y, k.size3.z,
                                           s.midTime[MidChannel::Size],
                                           InvMidTime(s.midTime[MidChannel::Size]),
                                           s.midHold[MidChannel::Size], s.sizeSmoothing);
    a.size = fSize * sizeScale;
    const Vector3f rgb = vs::InterpolateValue3(
        fAge, {k.color3[0].x, k.color3[0].y, k.color3[0].z},
        {k.color3[1].x, k.color3[1].y, k.color3[1].z},
        {k.color3[2].x, k.color3[2].y, k.color3[2].z},
        s.midTime[MidChannel::Color], InvMidTime(s.midTime[MidChannel::Color]),
        s.midHold[MidChannel::Color], s.colorSmoothing);
    const f32 alpha = vs::InterpolateValue(fAge, k.color3[0].w, k.color3[1].w,
                                           k.color3[2].w, s.midTime[MidChannel::Alpha],
                                           InvMidTime(s.midTime[MidChannel::Alpha]),
                                           s.midHold[MidChannel::Alpha], s.colorSmoothing);
    a.color = {rgb.x, rgb.y, rgb.z, alpha};
    return a;
}

/// The averaged direction of the two adjacent samples (Ribbon.fx:446),
/// one-sided at the ends. Both centrelines read their frame off the geometry
/// this way -- the spline always, a trail on the accurate/legacy techniques.
template <class PosAt>
Vector3f Sc2GeometryTangent(usize i, usize count, PosAt&& posAt) {
    if (i == 0)
        return vs::Sub(posAt(1), posAt(0));
    if (i + 1 == count)
        return vs::Sub(posAt(i), posAt(i - 1));
    return vs::Sub(posAt(i + 1), posAt(i - 1));
}

/// One strip vertex: position and shading frame, the node's colour, and the UV
/// pair the per-layer mappings pick from — (ringU, V) and the explicit-UV-2/3
/// swizzle (V, ringU) (`Ribbon.fx:229-233`), or Heroes' two Vs over the ringU.
M3WorldVertex StripVertex(const Vector3f& pos, const Vector3f& normal, const Vector3f& tangent,
                          const Vector3f& binormal, f32 u, const StripNode& n) {
    M3WorldVertex w;
    w.position = pos;
    w.normal = normal;
    w.tangent = {tangent.x, tangent.y, tangent.z, 0.0f};
    w.binormal = {binormal.x, binormal.y, binormal.z, 0.0f};
    w.color = n.color;
    w.uv = n.heroes ? Vector4f{u, n.v, n.heroesV.x, n.heroesV.y} : Vector4f{u, n.v, n.v, u};
    return w;
}

/// Billboard / planar: two edge vertices per node, bridged into quads. U runs
/// across the width (0/1); V is the node's V along the length. The frame is
/// the vertex shader's (`vs::BuildFrame`): normal, tangent = -binormal,
/// binormal = -trail tangent.
i32 EmitFlatStrip(const std::vector<StripNode>& nodes, const Sc2Section& sec,
                  const Vector3f& camDir, std::vector<M3WorldVertex>& out) {
    const i32 before = (i32)out.size();
    struct Edge {
        Vector3f top, bot;
        vs::Frame frame;
        const StripNode* node;
    };
    std::vector<Edge> ev;
    ev.reserve(nodes.size());
    for (const StripNode& n : nodes) {
        const vs::Frame f = vs::BuildFrame(static_cast<int>(sec.xsec), n.tangent, n.up,
                                           camDir, 1.0f, 1.0f, n.twist, sec.smoothPath);
        const Vector3f half = vs::Scale(f.offset, n.size);
        ev.push_back({vs::Add(n.pos, half), vs::Sub(n.pos, half), f, &n});
    }
    const auto vert = [](const Edge& e, bool top) {
        return StripVertex(top ? e.top : e.bot, e.frame.normal, e.frame.tangent, e.frame.binormal,
                           top ? 0.0f : 1.0f, *e.node);
    };
    for (usize i = 0; i + 1 < ev.size(); ++i) {
        const Edge& a = ev[i];
        const Edge& b = ev[i + 1];
        out.push_back(vert(a, true));
        out.push_back(vert(a, false));
        out.push_back(vert(b, true));
        out.push_back(vert(a, false));
        out.push_back(vert(b, false));
        out.push_back(vert(b, true));
    }
    return (i32)out.size() - before;
}

/// The plane a tube's ring lies in: BuildFrame's post-twist normal and
/// binormal at a node.
void TubeRingAxes(const Sc2Section& sec, const Vector3f& t, const Vector3f& up, f32 twist, Vector3f& N,
                  Vector3f& B) {
    Vector3f binormal, normal;
    if (sec.smoothPath) {
        binormal = up;
        normal = vs::SafeNormalize(vs::Cross3(t, binormal), Vector3f{0, 0, 1});
    } else {
        binormal = vs::SafeNormalize(vs::Cross3(t, up), Vector3f{0, 1, 0});
        normal = vs::SafeNormalize(vs::Cross3(t, binormal), Vector3f{0, 0, 1});
    }
    const vs::Mat3 rot = vs::MakeRotation(twist, t);
    B = vs::MulVecMat3(binormal, rot);
    N = vs::MulVecMat3(normal, rot);
}

/// Ring point @p k's outward offset, before the half width: normalized for a
/// cylinder; a star pinches its even spokes to @p innerRadius (Ribbon.fx:527).
Vector3f TubeRingOffset(const Sc2Section& sec, const Vector3f& N, const Vector3f& B, i32 k, f32 innerRadius) {
    const f32 th = kTwoPi * (f32)k / (f32)sec.ringEdges;
    const f32 cs = std::cos(th), sn = std::sin(th);
    if (sec.xsec == m3::RibbonType::Cylinder)
        return vs::SafeNormalize(vs::Add(vs::Scale(N, cs), vs::Scale(B, sn)), Vector3f{0, 0, 1});
    // Star (BuildCrossSection type 3): EVEN spokes pinch to innerRadius,
    // odd spokes stay at the outer radius — index 0 is inner. The ring
    // holds 2·edges points (set at the call site), one inner + one outer
    // per authored edge.
    const f32 mag = ((k & 1) == 0) ? innerRadius : 1.0f;
    return vs::Add(vs::Scale(N, cs * mag), vs::Scale(B, sn * mag));
}

/// Cylinder / star: a ring of `sec.ringEdges` vertices per node - the section
/// perpendicular to the trail - with consecutive rings bridged into a closed
/// tube (Ribbon.fx:521). The ring plane is BuildFrame's post-twist
/// normal/binormal; the outward offset is the vertex normal, so the tube shades
/// as a tube instead of a flat strip that vanishes edge-on.
i32 EmitTubeStrip(const std::vector<StripNode>& nodes, const Sc2Section& sec,
                  f32 innerRadius, std::vector<M3WorldVertex>& out) {
    const i32 before = (i32)out.size();
    const i32 ringEdges = sec.ringEdges;
    auto ringAxes = [&](const StripNode& n, Vector3f& N, Vector3f& B) {
        TubeRingAxes(sec, n.tangent, n.up, n.twist, N, B);
    };
    // One ring vertex: its outward direction, its world position, and the
    // frame: the offset is the normal (the star's raw, pinched one, as the
    // shader takes it), the trail tangent the tangent, cross(T, N) the
    // binormal.
    auto ringVert = [&](const StripNode& n, const Vector3f& N, const Vector3f& B, i32 k,
                        f32 u) {
        const f32 th = kTwoPi * (f32)k / (f32)ringEdges;
        const f32 cs = std::cos(th), sn = std::sin(th);
        const Vector3f o = TubeRingOffset(sec, N, B, k, innerRadius);
        const Vector3f t = n.tangent;
        // A spoke pinched to a zero inner radius has no offset to shade by;
        // it takes its direction.
        const Vector3f nrm = (vs::Dot3(o, o) > 1e-12f)
                                 ? o
                                 : vs::SafeNormalize(vs::Add(vs::Scale(N, cs), vs::Scale(B, sn)),
                                                     Vector3f{0, 0, 1});
        return StripVertex(vs::Add(n.pos, vs::Scale(o, n.size)), nrm, t, vs::Cross3(t, nrm), u, n);
    };
    for (usize i = 0; i + 1 < nodes.size(); ++i) {
        Vector3f Na, Ba, Nb, Bb;
        ringAxes(nodes[i], Na, Ba);
        ringAxes(nodes[i + 1], Nb, Bb);
        for (i32 k = 0; k < ringEdges; ++k) {
            const i32 k1 = (k + 1) % ringEdges;
            const f32 ua = (f32)k / (f32)ringEdges;
            const f32 ub = (f32)(k + 1) / (f32)ringEdges;
            const M3WorldVertex a0 = ringVert(nodes[i], Na, Ba, k, ua);
            const M3WorldVertex a1 = ringVert(nodes[i], Na, Ba, k1, ub);
            const M3WorldVertex b0 = ringVert(nodes[i + 1], Nb, Bb, k, ua);
            const M3WorldVertex b1 = ringVert(nodes[i + 1], Nb, Bb, k1, ub);
            out.push_back(a0);
            out.push_back(a1);
            out.push_back(b0);
            out.push_back(a1);
            out.push_back(b1);
            out.push_back(b0);
        }
    }
    return (i32)out.size() - before;
}

/// Expand a node centreline into the ribbon's cross-section. Both BUILD paths
/// fill a list of StripNode and hand it here, so the section math
/// (Ribbon.fx 4.1/4.7) lives once regardless of how the centreline was made.
i32 EmitSc2Strip(const std::vector<StripNode>& nodes, const Sc2Section& sec,
                 const Vector3f& camDir, f32 innerRadius, std::vector<M3WorldVertex>& out) {
    return sec.tube ? EmitTubeStrip(nodes, sec, innerRadius, out)
                    : EmitFlatStrip(nodes, sec, camDir, out);
}

/// Whether @p m does more than turn, move and scale evenly.
bool Skews(const Matrix44f& m) {
    const Vector3f r[3] = {{m.data[0][0], m.data[0][1], m.data[0][2]},
                           {m.data[1][0], m.data[1][1], m.data[1][2]},
                           {m.data[2][0], m.data[2][1], m.data[2][2]}};
    const f32 len = vs::Dot3(r[0], r[0]);
    const f32 slack = 2.0e-3f * (std::max)({len, vs::Dot3(r[1], r[1]), vs::Dot3(r[2], r[2])});
    return std::fabs(vs::Dot3(r[1], r[1]) - len) > slack || std::fabs(vs::Dot3(r[2], r[2]) - len) > slack ||
           std::fabs(vs::Dot3(r[0], r[1])) > slack || std::fabs(vs::Dot3(r[0], r[2])) > slack ||
           std::fabs(vs::Dot3(r[1], r[2])) > slack || vs::Dot3(vs::Cross3(r[0], r[1]), r[2]) < 0.0f;
}

/// EmitSc2Strip for a strip kept in its emitter's space, which the shader
/// widens there and only then puts through the emitter's matrix @p world
/// (`Ribbon.fx:590-597`). The nodes come posed, their sizes at the matrix's
/// longest row, so only a matrix that skews the section needs the way back.
i32 EmitLocalSc2Strip(std::vector<StripNode>& nodes, const Sc2Section& sec, const Vector3f& camDir,
                      f32 innerRadius, const Matrix44f& world, std::vector<M3WorldVertex>& out) {
    const f32 units = MaxRowLength(world);
    if (!(units > 0.0f) || !Skews(world))
        return EmitSc2Strip(nodes, sec, camDir, innerRadius, out);
    const Matrix44f inverse = Matrix44f::inverse(world);
    if (!std::isfinite(inverse.data[0][0]) || !(MaxRowLength(inverse) > 0.0f))
        return EmitSc2Strip(nodes, sec, camDir, innerRadius, out);
    const auto turn = [](const Vector3f& v, const Matrix44f& m) {
        return vs::SafeNormalize(whiteout::transform_normal(v, m), v);
    };
    for (StripNode& n : nodes) {
        n.pos = whiteout::transform_point(n.pos, inverse);
        n.tangent = turn(n.tangent, inverse);
        n.up = turn(n.up, inverse);
        n.size /= units;
    }
    const usize first = out.size();
    const i32 added = EmitSc2Strip(nodes, sec, turn(camDir, inverse), innerRadius, out);
    for (usize i = first; i < out.size(); ++i) {
        M3WorldVertex& v = out[i];
        const Vector3f t = turn({v.tangent.x, v.tangent.y, v.tangent.z}, world);
        const Vector3f b = turn({v.binormal.x, v.binormal.y, v.binormal.z}, world);
        v.position = whiteout::transform_point(v.position, world);
        v.normal = turn(v.normal, world);
        v.tangent = {t.x, t.y, t.z, v.tangent.w};
        v.binormal = {b.x, b.y, b.z, v.binormal.w};
    }
    return added;
}

} // namespace

void Sc2SectionPoints(const Sc2Section& sec, const Vector3f& pos, const Vector3f& tangent, const Vector3f& up,
                      f32 halfWidth, f32 twist, f32 innerRadius, const Vector3f& cameraDir,
                      std::vector<Vector3f>& out) {
    out.clear();
    if (sec.tube) {
        Vector3f N, B;
        TubeRingAxes(sec, tangent, up, twist, N, B);
        for (i32 k = 0; k < sec.ringEdges; ++k)
            out.push_back(vs::Add(pos, vs::Scale(TubeRingOffset(sec, N, B, k, innerRadius), halfWidth)));
        return;
    }
    const vs::Frame f = vs::BuildFrame(static_cast<int>(sec.xsec), tangent, up, cameraDir, 1.0f, 1.0f, twist,
                                       sec.smoothPath);
    const Vector3f half = vs::Scale(f.offset, halfWidth);
    out.push_back(vs::Add(pos, half));
    out.push_back(vs::Sub(pos, half));
}

namespace sc2 {

f32 NoiseMute(f32 t, f32 edge, bool spline) {
    // The near edge, or else the far one on a spline: alternatives, never a product.
    if (t < edge)
        return t / edge;
    if (edge != 0.0f && t > (1.0f - edge) && spline)
        return (1.0f - t) / edge;
    return 1.0f;
}

Vector3f NoiseDisplacement(f32 t, f32 headU, f32 amplitude, f32 frequency,
                           f32 coherence, f32 edge, bool spline) {
    // `FillVertices_Animated`'s order: the mute first, then the two
    // coordinates, then three samples each times the muted amplitude.
    const f32 amp = amplitude * NoiseMute(t, edge, spline);
    const f32 u = t * frequency;
    const f32 w = coherence * headU;
    const auto& table = ::whiteout::flakes::renderer::sc2::GlobalNoiseTable();
    return {table.Sample3D(u, w, 0.0f) * amp, table.Sample3D(u, w, kNoiseZ1) * amp,
            table.Sample3D(u, w, kNoiseZ2) * amp};
}

} // namespace sc2

// ---------------------------------------------------------------------------
// Draw records: one strip, one record per pass.
// ---------------------------------------------------------------------------

i32 RibbonEmitter::BuildStage(const RibbonBuildContext& ctx, std::vector<Vertex>& out,
                              std::vector<RibbonDrawList>& outDraws,
                              std::vector<M3WorldVertex>* sc2Out) const {
    // The one place BUILD reads the family. Each arm returns; nothing falls
    // through into a body written below the switch.
    switch (desc_.family) {
    case RibbonDesc::Family::Wc3:
        return BuildStageWc3(out, outDraws);
    case RibbonDesc::Family::Sc2:
        return BuildStageSc2(ctx, out, outDraws, sc2Out);
    }
    return 0;
}

i32 RibbonEmitter::BuildStageSc2(const RibbonBuildContext& ctx, std::vector<Vertex>& out,
                                 std::vector<RibbonDrawList>& outDraws,
                                 std::vector<M3WorldVertex>* sc2Out) const {
    if (desc_.sc2.unresolved)
        return 0;
    // The M3 material's own vertex; projected onto `renderer::Vertex` for a
    // caller without the SC2 stream (the BLS fallback, the sim tests).
    std::vector<M3WorldVertex> local;
    std::vector<M3WorldVertex>& strip = sc2Out ? *sc2Out : local;
    const i32 offset = sc2Out ? (i32)sc2Out->size() : (i32)out.size();
    const i32 added =
        desc_.sc2.hasSpline ? BuildStripSplineSc2(ctx, strip) : BuildStripSc2(ctx, strip);
    if (added <= 0)
        return 0;
    if (!sc2Out) {
        for (const M3WorldVertex& w : local)
            out.push_back({w.position, vs::SafeNormalize(w.normal, Vector3f{0, 0, 1}), w.color,
                           {w.uv.x, w.uv.y}});
    }

    // One draw record per resolved M3 surface (blend + lighting) — a composite
    // material's sections are passes over the one strip. m3Surface == -1
    // falls back to the BLS path.
    const i32 passes = desc_.sc2.m3Surface >= 0 ? (std::max)(desc_.sc2.m3SurfaceCount, 1) : 1;
    for (i32 k = 0; k < passes; ++k) {
        RibbonDrawList dl;
        dl.vertexOffset = offset;
        dl.vertexCount = added;
        dl.priorityPlane = desc_.priorityPlane;
        dl.m3Surface = desc_.sc2.m3Surface >= 0 ? desc_.sc2.m3Surface + k : -1;
        dl.sc2Stream = sc2Out != nullptr;
        dl.twoSided = true;
        // The transparent sort reads the emitter's position, not the strip's
        // oldest vertex.
        dl.worldOrigin = currPos_;
        outDraws.push_back(dl);
    }
    return added;
}

i32 RibbonEmitter::BuildStageWc3(std::vector<Vertex>& out,
                                 std::vector<RibbonDrawList>& outDraws) const {
    const i32 offset = (i32)out.size();
    const i32 added = BuildStrip(out);
    if (added <= 0)
        return 0;

    RibbonDrawList dl;
    dl.vertexOffset = offset;
    dl.vertexCount = added;
    dl.priorityPlane = desc_.priorityPlane;
    dl.textureId = desc_.textureId;
    dl.filterMode = desc_.filterMode;
    dl.unshaded = desc_.unshaded;
    dl.twoSided = desc_.twoSided;
    dl.wow = desc_.wow;
    std::copy(std::begin(state_.uvScale), std::end(state_.uvScale), std::begin(dl.uvScale));
    std::copy(std::begin(uvOffset_), std::end(uvOffset_), std::begin(dl.uvOffset));
    dl.worldOrigin = out[(usize)offset].position;
    outDraws.push_back(dl);
    return added;
}

// ---------------------------------------------------------------------------
// WC3 family: the baked top/bot pair is already its own two-corner strip, so
// it bypasses the section expander entirely.
// ---------------------------------------------------------------------------

i32 RibbonEmitter::BuildStripByLength(std::vector<Vertex>& out) const {
    // The oldest point drawn is dead and the next alive, and the strip ends
    // between them, where the lifespan runs out (`0x1419B8BB0`).
    const f32 lifeSpan = SimLifespan();
    usize first = 0;
    while (first + 1 < edges_.size() && edges_[first + 1].age >= lifeSpan)
        ++first;
    if (first + 1 >= edges_.size())
        return 0;
    std::vector<RibbonElement> points(edges_.begin() + static_cast<std::ptrdiff_t>(first), edges_.end());
    if (points[0].age >= lifeSpan) {
        const f32 young = lifeSpan - points[1].age;
        const f32 keep = young / (points[0].age - points[1].age);
        points[0].top = points[1].top + (points[0].top - points[1].top) * keep;
        points[0].bot = points[1].bot + (points[0].bot - points[1].bot) * keep;
    }

    std::vector<f32> fromTail(points.size(), 0.0f);
    for (usize i = 1; i < points.size(); ++i) {
        const Vector3f a = (points[i - 1].top + points[i - 1].bot) * 0.5f;
        const Vector3f b = (points[i].top + points[i].bot) * 0.5f;
        fromTail[i] = fromTail[i - 1] + (b - a).length();
    }
    const f32 mapped = (std::max)(fromTail.back(), kWowMinMappedLength * state_.unitScale);

    const Vector4f colour = {state_.color.x, state_.color.y, state_.color.z, state_.alpha};
    const Vector3f normal = {1, 0, 0};
    const usize before = out.size();
    for (usize i = 0; i + 1 < points.size(); ++i) {
        const RibbonElement& e0 = points[i];
        const RibbonElement& e1 = points[i + 1];
        const f32 u0 = 1.0f - fromTail[i] / mapped;
        const f32 u1 = 1.0f - fromTail[i + 1] / mapped;

        out.push_back({e0.top, normal, colour, {u0, 0.0f}});
        out.push_back({e0.bot, normal, colour, {u0, 1.0f}});
        out.push_back({e1.top, normal, colour, {u1, 0.0f}});

        out.push_back({e0.bot, normal, colour, {u0, 1.0f}});
        out.push_back({e1.bot, normal, colour, {u1, 1.0f}});
        out.push_back({e1.top, normal, colour, {u1, 0.0f}});
    }
    return static_cast<i32>(out.size() - before);
}

i32 RibbonEmitter::BuildStrip(std::vector<Vertex>& out) const {
    if (desc_.behavior.mapByLength)
        return BuildStripByLength(out);
    if (state_.visibility <= 0.0f || edges_.size() < 2)
        return 0;

    // Sprite-sheet cell, in the client's own axis assignment: U divides by ROWS
    // and is indexed by slot/cols, V divides by COLS and is indexed by slot%cols.
    // That is the transpose of the obvious reading, so it is transcribed, not
    // inferred. The slot arrives from an animation track, so clamp it instead of
    // trusting it into the divide.
    const i32 rows = (std::max)(desc_.rows, 1);
    const i32 cols = (std::max)(desc_.cols, 1);
    const i32 slot = std::clamp(state_.slot, 0, rows * cols - 1);

    const f32 cellU = 1.0f / static_cast<f32>(rows);
    const f32 cellV = 1.0f / static_cast<f32>(cols);
    const i32 slotRow = slot / cols;
    const i32 slotCol = slot % cols;
    const f32 texL = cellU * slotRow;
    const f32 texT = cellV * slotCol;
    const f32 texB = texT + cellV;
    const f32 texDU = cellU;

    const f32 ooLife = 1.0f / SimLifespan();

    const Vector3f own = desc_.decodesColor ? Vector3f{core::SrgbToLinear(state_.color.x),
                                                       core::SrgbToLinear(state_.color.y),
                                                       core::SrgbToLinear(state_.color.z)}
                                            : state_.color;
    const Vector4f vertColor = {own.x, own.y, own.z, state_.alpha};
    const Vector3f normal = {1, 0, 0};

    const i32 before = (i32)out.size();
    const i32 numEdges = (i32)edges_.size();
    for (i32 i = 0; i < numEdges - 1; i++) {
        const auto& e0 = edges_[i];
        const auto& e1 = edges_[i + 1];

        const f32 u0 = texDU * e0.age * ooLife + texL;
        const f32 u1 = texDU * e1.age * ooLife + texL;

        out.push_back({e0.top, normal, vertColor, {u0, texT}});
        out.push_back({e0.bot, normal, vertColor, {u0, texB}});
        out.push_back({e1.top, normal, vertColor, {u1, texT}});

        out.push_back({e0.bot, normal, vertColor, {u0, texB}});
        out.push_back({e1.bot, normal, vertColor, {u1, texB}});
        out.push_back({e1.top, normal, vertColor, {u1, texT}});
    }
    return (i32)out.size() - before;
}

// ---------------------------------------------------------------------------
// SC2 trail: four steps, in the order the data settles.
// ---------------------------------------------------------------------------

/// Step 1: every live element's displaced world position and frame, plus the
/// synthesised live head. @p elements gains that head, so a node's `src`
/// indexes one list and the head needs no special case downstream.
void RibbonEmitter::CollectNodesSc2(std::vector<RibbonElement>& elements,
                                    std::vector<Sc2Node>& nodes) const {
    const auto& s = desc_.sc2;
    const Matrix44f& xform = state_.transform;
    const bool worldSpace = s.IsWorldSpace();

    nodes.reserve(elements.size() + 1);

    // Legacy: position/velocity were integrated per-tick and stored on the
    // element (Simulate_Type4), so BUILD reads them directly — the VS sets
    // b_proceduralPosition = false there. The analytic techniques reconstruct
    // the closed-form drag/gravity displacement (the VS's
    // b_proceduralPosition path), as the length walk does.
    auto appendNode = [&](usize index) {
        const RibbonElement& e = elements[index];
        if (e.deathU - e.birthU <= 0.0f)
            return;
        const ElementMotion m = ElementMotionSc2(e);
        const Vector3f& localPos = m.pos;
        const Vector3f& localVel = m.vel;
        Sc2Node n;
        if (worldSpace) {
            n.pos = localPos;
            n.tangent = vs::Scale(localVel, -1.0f); // provisional (velTangent)
            n.up = e.up;
        } else {
            n.pos = whiteout::transform_point(localPos, xform);
            n.tangent = whiteout::transform_normal(vs::Scale(localVel, -1.0f), xform);
            n.up = whiteout::transform_normal(e.up, xform);
        }
        n.up = vs::SafeNormalize(n.up, Vector3f{0, 0, 1});
        n.src = index;
        n.birthU = e.birthU;
        n.birthPos = e.birthPos;
        n.travelled = e.travelled;
        nodes.push_back(n);
    };
    for (usize i = 0; i < elements.size(); ++i)
        appendNode(i);
    // Live head, while the emitter lays segments (D8). The game restamps its
    // head element only when a segment is appended; our edges_ are appended at
    // the sub-frame emission cadence (divisions/maxLength, ~one segment per 8
    // frames for Tyrael's wings), so without a head the newest strip vertex is
    // a discrete spawn: arcFront — hence rpVScale, hence every node's V→size/
    // twist — jumps on each spawn and retire, the Tyrael-wing / Zealot-hair
    // twinkle at rest. Synthesising the head each frame anchors the leading
    // edge to the emitter (birthU == headU keeps the newest age at 0). A
    // recorded deviation; once emission stops the trail detaches as the
    // game's does.
    if (sc2_->Emitting()) {
        elements.push_back(MakeSegmentSc2(sc2_->headU));
        appendNode(elements.size() - 1);
    }
}

/// Step 2: the frame's tangent. The procedural techniques keep the analytic
/// velocity step 1 wrote; the accurate-tangent and legacy ones read the trail
/// geometry instead, which retail precomputes on the CPU.
void RibbonEmitter::ResolveTangentsSc2(std::vector<Sc2Node>& nodes,
                                       bool velTangent) const {
    // Tangent source (Ribbon.fx:409/446): -instVel degenerates to {1,0,0} for a
    // slow world trail, so a tube built from it collapses to a line - the
    // geometry tangent is what makes a world-space ribbon read as a spreading
    // trail.
    // Geometry tangents for the accurate/legacy techniques: the averaged
    // direction of the two adjacent segments (Ribbon.fx:446), one-sided at the
    // ends. The procedural techniques keep the analytic velocity above.
    if (!velTangent) {
        const auto posAt = [&](usize i) { return nodes[i].pos; };
        std::vector<Vector3f> tan(nodes.size());
        for (usize i = 0; i < nodes.size(); ++i)
            tan[i] = Sc2GeometryTangent(i, nodes.size(), posAt);
        for (usize i = 0; i < nodes.size(); ++i)
            nodes[i].tangent = tan[i];
    }
    for (Sc2Node& n : nodes)
        n.tangent = vs::SafeNormalize(n.tangent, Vector3f{1, 0, 0});

}

/// Step 3: fAge per node, and in length mode the arc walk and tail cut that
/// define it. The only step the cull method reaches.
void RibbonEmitter::ResolveAgeSc2(const std::vector<RibbonElement>& elements,
                                  std::vector<Sc2Node>& nodes, Sc2Cut* cut, bool trueStrip) const {
    const auto& s = desc_.sc2;
    const bool legacy = IntegratesOnCpu(s.simTechnique);
    // fAge per node. Time mode (cullMethod 0): the age fraction over the
    // segment's own lifespan (Ribbon.fx:387). Length mode (cullMethod 1): the
    // strip is culled to `maxLength` of centreline for GEOMETRY, and V is
    // ARC-based, not an age proxy (RIBBON_REVIEW_FINDINGS A4/A9/DRIFT-3, from
    // Simulate_Type4 0x1029604A0 phase 2 and Simulate_Type2 0x10295F520):
    //   tech 4 (legacy):    V = arcFromHead / (unitScale·maxLength), per segment;
    //   tech 2/3 (analytic): V = age · rpVScale, rpVScale = 1/(headU − cutU),
    //     cut = the birthU interpolated at the arc = maxLength point.
    // The arc is measured in render space, so unitScale cancels against maxLen —
    // the denominator is the AUTHORED length (stable), so V does not pulse with
    // the flapping geometry (the earlier speed/maxLength age-proxy dropped the
    // worldScale factor and mis-stretched under variable emitter speed).
    // flags & 0x1000 (UseLengthAndTime) maxes V with the time fraction. Nodes run
    // oldest (front) → head (back).
    const bool lengthMode = (s.cullMethod == CullMethod::Length);
    // In the emitter matrix's scale (R7): every length technique scales its
    // cut by the longest row, so a scaled bone lengthens the trail.
    const f32 maxLen = state_.sc2.maxLength * MaxRowLength(state_.transform);
    if (lengthMode && maxLen > 0.0f) {
        // The walk the simulators recycle by (sc2::WalkArc), from the head node
        // through the rest; the tail lands on maxLength.
        const usize head = nodes.size() - 1;
        std::vector<Vector3f> points(head);
        for (usize i = 0; i < head; ++i)
            points[i] = nodes[i].pos;
        std::vector<f32> arcFromHead(nodes.size(), 0.0f); // render-space arc head→node
        const sc2::ArcCut walk = sc2::WalkArc(nodes[head].pos, points, maxLen, arcFromHead.data());
        const bool cutFound = walk.cut;
        usize keepFrom = 0;
        f32 cutU = elements[nodes.front().src].birthU; // oldest kept birthU (no-cut default)
        // A replay past the cut (`Replay::extension`) runs the strip on to
        // the farther cut; V and the cut it reports stay on the true one.
        const f32 extension = trueStrip ? 1.0f : s.replay.extension;
        if (cutFound && extension > 1.0f) {
            const usize k = walk.crossing;
            const f32 newerU = elements[nodes[k + 1].src].birthU;
            cutU = newerU + (elements[nodes[k].src].birthU - newerU) * walk.t;
            const sc2::ArcCut far = sc2::WalkArc(nodes[head].pos, points, maxLen * extension, arcFromHead.data());
            if (far.cut) {
                nodes[far.crossing].pos = far.pos;
                arcFromHead[far.crossing] = maxLen * extension;
                keepFrom = far.crossing;
            }
            if (cut) {
                cut->node = static_cast<i32>(k - keepFrom);
                cut->point = walk.pos;
            }
        } else if (cutFound) {
            const usize k = walk.crossing;
            const f32 newerU = elements[nodes[k + 1].src].birthU;
            nodes[k].pos = walk.pos;
            arcFromHead[k] = maxLen;
            cutU = newerU + (elements[nodes[k].src].birthU - newerU) * walk.t;
            keepFrom = k;
            if (cut) {
                cut->node = 0;
                cut->point = walk.pos;
            }
        }
        if (keepFrom > 0) {
            const auto cut = static_cast<std::ptrdiff_t>(keepFrom);
            nodes.erase(nodes.begin(), nodes.begin() + cut);
            arcFromHead.erase(arcFromHead.begin(), arcFromHead.begin() + cut);
        }
        // rpVScale (Simulate_Type2/3 0x10295F520/0x10295FBE0 phase-2 arc walk):
        // V spreads the arc fraction over the age span from the head. A cut
        // anchors it at headU→cutU (V reaches 1 at the cut); an UNCUT trail
        // (arc < maxLength, incl. at rest) reaches only arc/maxLength at the
        // oldest. The binary writes uncut = v45/(v72−v41) with v72 = the newest
        // element's birthU and v41 = the oldest's. The newest element is the
        // persistent head (pBuffer[3]) that UpdateHeadSegment re-stamps every
        // frame at birthU==headU, so v72==headU; the synthesised live head above
        // is that element, so headU−cutU (cutU = the oldest birthU here) is
        // exactly v72−v41. cutFound mirrors the binary's cut flag — any element
        // whose cumulative arc reaches maxLength, including one landing on the
        // oldest node (keepFrom 0 but cutFound).
        const f32 headU = sc2_->headU;
        const f32 span = headU - cutU;
        const f32 rpVScale =
            (span <= kArcEpsilon) ? 0.0f
            : cutFound      ? 1.0f / span
                            : (arcFromHead.front() / maxLen) / span;
        const bool useLengthAndTime = s.UsesLengthAndTime();
        for (usize i = 0; i < nodes.size(); ++i) {
            f32 v = legacy ? (arcFromHead[i] / maxLen)                    // tech 4
                           : (headU - elements[nodes[i].src].birthU) * rpVScale;   // tech 2/3
            if (useLengthAndTime)
                v = (std::max)(v, vs::FAge(headU, elements[nodes[i].src].birthU,
                                           elements[nodes[i].src].deathU, 1.0f));
            nodes[i].fAge = (std::min)(v, 1.0f);
        }
    } else {
        for (Sc2Node& n : nodes)
            n.fAge = vs::FAge(sc2_->headU, elements[n.src].birthU, elements[n.src].deathU, 1.0f);
    }

}

/// Step 4: twist, size, colour and the noise wobble, now that fAge is settled.
void RibbonEmitter::SampleAttributesSc2(const std::vector<RibbonElement>& elements,
                                        std::vector<Sc2Node>& nodes) const {
    const auto& s = desc_.sc2;
    const bool legacy = IntegratesOnCpu(s.simTechnique);
    // R7: a world-space segment carries the emitter's scale from birth, so only
    // the actor's own is left; a local strip scales with the matrix now.
    const f32 widthUnits =
        s.IsWorldSpace() ? state_.unitScale : MaxRowLength(state_.transform);
    // Interpolated scalars, now that fAge is settled. The sampled size is model
    // units; the half-width is added in WORLD space, so it takes the
    // model->renderer factor by hand (as EmitWc3 rescales above/below).
    for (Sc2Node& n : nodes) {
        const RibbonElement& e = elements[n.src];
        Sc2Keys keys;
        keys.size3 = e.size3;
        // The GPU vertex's size lane (FillVertices_Line, techniques 0/2/3,
        // O10): magnitude capped at 10, a negative component packed as zero,
        // so a negative key no longer flips the strip.
        if (!legacy)
            keys.size3 = {std::clamp(keys.size3.x, 0.0f, 10.0f), std::clamp(keys.size3.y, 0.0f, 10.0f),
                          std::clamp(keys.size3.z, 0.0f, 10.0f)};
        keys.rotation3 = e.rotation3;
        for (i32 c = 0; c < ColorStop::kCount; ++c)
            keys.color3[c] = e.color3[c];
        const Sc2Attributes attr =
            Sc2SampleAttributes(n.fAge, keys, s, kSizeHalfScale * widthUnits);
        n.twist = attr.twist;
        n.size = attr.size;
        n.color = attr.color;
        n.v = n.fAge; // V = fAge (RE 4.6)

        // Noise displacement (RE 4.3): a per-node positional wobble, present
        // only for legacy ribbons that authored noise (which is what demoted
        // them to legacy), in the space its points are kept in: a local strip's
        // turns and scales with the emitter's matrix. Muted toward the head only.
        if (legacy && s.HasNoise()) {
            const bool world = s.IsWorldSpace();
            n.noise = sc2::NoiseDisplacement(n.fAge, sc2_->headU, s.noiseAmplitude * (world ? widthUnits : 1.0f),
                                             s.noiseFrequency, s.noiseCoherence, s.noiseEdge, /*spline=*/false);
            if (!world)
                n.noise = whiteout::transform_normal(n.noise, state_.transform);
            n.pos = vs::Add(n.pos, n.noise);
        }
    }

}

void RibbonEmitter::Sc2Nodes(std::vector<Sc2Node>& nodes) const {
    Sc2Cut cut;
    Sc2Nodes(nodes, cut);
}

void RibbonEmitter::Sc2Nodes(std::vector<Sc2Node>& nodes, Sc2Cut& cut, bool trueStrip) const {
    cut = {};
    nodes.clear();
    if (!sc2_ || edges_.size() + (trueStrip ? 0 : sc2_->beyond.size()) < 2)
        return;
    // Four steps, in the order the data settles: where the nodes ARE, which way
    // they point, how far along the trail each one is, and what colour and size
    // that makes it. Only the third reaches the cull method and only the fourth
    // the material, so each one reads on its own.
    // A replay's strip on past the true end: what the trail retired, merged
    // back in by birth.
    std::vector<RibbonElement> elements(edges_.begin(), edges_.end());
    if (!trueStrip && !sc2_->beyond.empty()) {
        std::vector<RibbonElement> all;
        all.reserve(elements.size() + sc2_->beyond.size());
        std::merge(sc2_->beyond.begin(), sc2_->beyond.end(), elements.begin(), elements.end(),
                   std::back_inserter(all),
                   [](const RibbonElement& a, const RibbonElement& b) { return a.birthU < b.birthU; });
        elements = std::move(all);
    }
    CollectNodesSc2(elements, nodes);
    if (nodes.size() < 2) {
        nodes.clear();
        return;
    }
    ResolveTangentsSc2(nodes, TangentFromVelocity(desc_.sc2.simTechnique));
    ResolveAgeSc2(elements, nodes, &cut, trueStrip);
    SampleAttributesSc2(elements, nodes);
}

namespace {

/// Heroes' two Vs of a trail, @p nodes oldest first (0x10266DC30, ribbon.fx:
/// 492-505). UV 2 falls from 1 at the oldest to 0 at the head, by the share of
/// the length between births or of the segment count; UV 3 is the distance the
/// emitter had gone, negated. The other techniques give UV 3 the plain pair
/// turned round, which no shipped ribbon reads.
void MapHeroesStrip(const std::vector<Sc2Node>& nodes, bool byLength, std::vector<StripNode>& strip) {
    std::vector<f32> along(nodes.size(), 0.0f);
    for (usize i = 1; i < nodes.size(); ++i)
        along[i] = along[i - 1] + (byLength ? (nodes[i].birthPos - nodes[i - 1].birthPos).length() : 1.0f);
    const f32 whole = !along.empty() && along.back() >= kArcEpsilon ? along.back() : 1.0f;
    for (usize i = 0; i < nodes.size(); ++i) {
        strip[i].heroes = true;
        strip[i].heroesV = {1.0f - along[i] / whole, -nodes[i].travelled};
    }
}

} // namespace

i32 RibbonEmitter::BuildStripSc2(const RibbonBuildContext& ctx,
                                 std::vector<M3WorldVertex>& out) const {
    // A hidden bone stops a normal ribbon emitting (nodeActive) but its live
    // trail still draws: CRibbon_Draw (4.8 0x102958BC0) clears only the
    // emitting flag. A spline draws nothing hidden (BuildStripSplineSc2).
    const auto& s = desc_.sc2;
    const SimTechnique tech = s.simTechnique;

    std::vector<Sc2Node> nodes;
    Sc2Nodes(nodes);
    if (nodes.empty())
        return 0;

    // U across the width (0/1), V = fAge along the length (the SC2 clock puts
    // age on V, RE 4.6); the material's own tiling is separate. The section
    // expansion is shared with the spline path.
    std::vector<StripNode> strip;
    strip.reserve(nodes.size());
    for (const Sc2Node& n : nodes)
        strip.push_back({n.pos, n.tangent, n.up, n.size, n.twist, n.v, n.color});
    if (s.heroesUv)
        MapHeroesStrip(nodes, (static_cast<u32>(s.flags) & kUvByLengthFlag) != 0, strip);
    const Sc2Section section = Sc2SectionFor(s, UsesSmoothFrame(tech, false));
    return s.IsWorldSpace()
               ? EmitSc2Strip(strip, section, ctx.cameraDir, s.innerRadius, out)
               : EmitLocalSc2Strip(strip, section, ctx.cameraDir, s.innerRadius, state_.transform, out);
}

namespace {

/// B(t) = C0(1−t)³ + 3C1·t(1−t)² + 3C2·t²(1−t) + C3·t³, the weights in the
/// binary's order.
Vector3f SplinePointAt(const Vector3f (&p)[4], f32 t) {
    const f32 u = 1.0f - t;
    const f32 w0 = u * u * u, w1 = 3.0f * t * u * u, w2 = 3.0f * t * t * u, w3 = t * t * t;
    return {p[0].x * w0 + p[1].x * w1 + p[2].x * w2 + p[3].x * w3,
            p[0].y * w0 + p[1].y * w1 + p[2].y * w2 + p[3].y * w3,
            p[0].z * w0 + p[1].z * w1 + p[2].z * w2 + p[3].z * w3};
}

/// A 3×3 turn, times @p factor, as a row-vector matrix with no translation.
Matrix44f TurnOf(const vs::Mat3& m, f32 factor) {
    Matrix44f out = Matrix44f::identity();
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            out.data[r][c] = m.m[r][c] * factor;
    return out;
}

} // namespace

// ---------------------------------------------------------------------------
// SC2 spline (technique 1). One cubic Bezier from the single SRIB record - a
// whole-ribbon shape rebuilt each frame, not a trail of aged segments.
// Verified against CRibbon_Simulate_Spline (4.8 0x10295E170): control-point
// construction, persistent age-squared sag, 32 samples at t = i/31, V = 1 - t.
// ---------------------------------------------------------------------------

/// The Bezier control points, in WORLD space, with this frame's overlay waves
/// applied. The binary builds them emitter-local and multiplies by the emitter
/// world at draw; folding inv(emitterWorld)*emitterWorld away lets C0/C1 come
/// straight off the emitter frame and C3/C2 off the SRIB node frame, so no
/// matrix inverse is needed.
///
/// `sizeWave` and `alphaWave` come back because they are the two channels the
/// SAMPLING loop applies rather than the control points.
RibbonEmitter::Sc2SplineFrame RibbonEmitter::BuildSplineFrameSc2() const {
    Sc2SplineFrame f;
    const auto& s = desc_.sc2;
    const auto& sp = s.spline;
    const bool swap = s.SwapsYawPitch();

    const Matrix44f& ew = state_.transform;
    const Matrix44f& nw = state_.sc2.splineNodeTransform;

    // Overlay waves (W6). Simulate_Spline runs the wave clock on the whole-ribbon
    // age; a channel with a wave type REPLACES the base yaw/pitch (its else
    // branch reads the static value only when the type is 0), while the
    // speed/velocity waves ADD to the tangent-length factors (scaled by the
    // precomputed norm factors). All inert when the types are 0, so a spline
    // with no wave channels is byte-identical to the W5 base.
    const f32 ot = sc2_->splineAge;
    const f32 phase = state_.sc2.overlayPhase;
    const u32* wt = desc_.sc2.waveTypes;      // main: yaw/pitch/speed/size/alpha
    const u32* swt = sp.waveTypes;            // spline: yaw/pitch/velocity
    const auto mainWave = [&](i32 i) -> f32 {
        return wt[i] ? sc2::SampleWave(wt[i], state_.sc2.waveFreq[i] * ot + phase,
                                          state_.sc2.waveAmp[i])
                     : 0.0f;
    };
    const auto splWave = [&](i32 i) -> f32 {
        return swt[i] ? sc2::SampleWave(swt[i], state_.sc2.splineWaveFreq[i] * ot + phase,
                                           state_.sc2.splineWaveAmp[i])
                      : 0.0f;
    };
    const f32 ribYaw = wt[WaveChannel::Yaw] ? mainWave(WaveChannel::Yaw)
                                            : state_.sc2.yawDeg;
    const f32 ribPitch = wt[WaveChannel::Pitch] ? mainWave(WaveChannel::Pitch)
                                                : state_.sc2.pitchDeg;
    const f32 sribYaw = swt[SplineWaveChannel::Yaw] ? splWave(SplineWaveChannel::Yaw)
                                                    : state_.sc2.splineYawDeg;
    const f32 sribPitch = swt[SplineWaveChannel::Pitch]
                              ? splWave(SplineWaveChannel::Pitch)
                              : state_.sc2.splinePitchDeg;
    const vs::Mat3 rRib = sc2::YawPitchBasis(ribYaw, ribPitch, swap);
    const vs::Mat3 rSrib = sc2::YawPitchBasis(sribYaw, sribPitch, swap);
    const f32 baseFactor =
        state_.sc2.velocityBaseFactor +
        mainWave(WaveChannel::Speed) * sp.emissionVectorNormFactor;
    const f32 endFactor =
        state_.sc2.velocityEndFactor +
        splWave(SplineWaveChannel::Velocity) * sp.velocityNormFactor;

    // The four SRIB vec3s are DIRECT Bezier control points, each a POINT in its
    // own frame — Simulate_Spline (4.8 0x10295E170, pinned by O9) does NOT add
    // the endpoints to the tangents. C0/C1 are emissionOffset and the
    // RIB-rotated emissionVector·baseFactor, both through the emitter frame; C3/
    // C2 are endOffset and the SRIB-rotated endTangent·endFactor, both through
    // the SRIB node frame. C1 and C2 are transform_POINT (they take the frame's
    // translation too — O9's node-translate vector records C2 = nodeTranslate +
    // R_srib·endTangent, matching C3's translation with no cross term). Adding
    // the endpoints to the tangents was a documented-but-wrong RE guess (§3.4).
    const Vector3f c0 = whiteout::transform_point(sp.emissionOffset, ew);
    const Vector3f c1 = whiteout::transform_point(
        vs::Scale(vs::MulVecMat3(sp.emissionVector, rRib), baseFactor), ew);
    const Vector3f c3 = whiteout::transform_point(
        vs::MulVecMat3(sp.endOffset, rSrib), nw);
    const Vector3f c2 = whiteout::transform_point(
        vs::Scale(vs::MulVecMat3(sp.endTangent, rSrib), endFactor), nw);


    f.from[0] = ew;
    f.from[1] = TurnOf(rRib, baseFactor) * ew;
    f.from[2] = TurnOf(rSrib, endFactor) * nw;
    f.from[3] = TurnOf(rSrib, 1.0f) * nw;
    f.p[0] = vs::Add(c0, sc2_->sag[0]);
    const f32 sizeWave = mainWave(WaveChannel::Size);
    const f32 alphaWave = mainWave(WaveChannel::Alpha);
    f.p[1] = vs::Add(c1, sc2_->sag[1]);
    f.p[2] = vs::Add(c2, sc2_->sag[2]);
    f.p[3] = vs::Add(c3, sc2_->sag[3]);
    f.sizeWave = sizeWave;
    f.alphaWave = alphaWave;
    return f;
}

/// The cross-section up. A GPU spline (no noise) computes a STABILIZED up in
/// the VS from the control points - the mean plane normal, x-biased so
/// near-colinear points still resolve (Ribbon.fx:361, pinned by O12's
/// spline_up), all in the emitter's space, whose X the bias is. A fixed +Z twists a tube whenever the curve runs parallel to it
/// (the vertical Spine Crawler stalk). A noisy CPU spline instead writes
/// emitter +Z per element (RE 3.4), so that is kept for the noise path.
Vector3f RibbonEmitter::SplineUpSc2(const Sc2SplineFrame& f) const {
    const auto& s = desc_.sc2;
    const Matrix44f& ew = state_.transform;
    if (s.HasNoise()) {
        return vs::SafeNormalize(whiteout::transform_normal(Vector3f{0, 0, 1}, ew),
                                     Vector3f{0, 0, 1});
    } else {
        const Matrix44f inverse = Matrix44f::inverse(ew);
        const bool local = std::isfinite(inverse.data[0][0]) && MaxRowLength(inverse) > 0.0f;
        Vector3f p[4];
        for (int i = 0; i < 4; ++i)
            p[i] = local ? whiteout::transform_point(f.p[i], inverse) : f.p[i];
        Vector3f n0 = vs::Cross3(vs::Sub(p[1], p[0]), vs::Sub(p[3], p[0]));
        const Vector3f n1 = vs::Cross3(vs::Sub(p[2], p[3]), vs::Sub(p[0], p[3]));
        if (vs::Dot3(n0, n1) < 0.0f)
            n0 = vs::Scale(n0, -1.0f);
        n0 = vs::Add(n0, n1);
        n0.x += 1.0f;
        return vs::SafeNormalize(local ? whiteout::transform_normal(n0, ew) : n0, Vector3f{0, 0, 1});
    }
}

bool RibbonEmitter::SplineCurveSc2(Sc2SplineCurve& out) const {
    out = {};
    if (!sc2_ || !desc_.sc2.hasSpline)
        return false;
    const auto& s = desc_.sc2;

    // Three steps: where the curve IS, which way its section faces, and what
    // each sample along it looks like.
    const Sc2SplineFrame f = BuildSplineFrameSc2();
    for (int i = 0; i < 4; ++i) {
        out.p[i] = f.p[i];
        out.from[i] = f.from[i];
        out.sag[i] = sc2_->sag[i];
    }
    out.up = SplineUpSc2(f);
    out.age = sc2_->splineAge;
    const f32 sizeWave = f.sizeWave, alphaWave = f.alphaWave;

    out.samples.resize(kSplineSamples);
    for (i32 i = 0; i < kSplineSamples; ++i)
        out.samples[static_cast<usize>(i)] = SplinePointAt(f.p, static_cast<f32>(i) / (kSplineSamples - 1.0f));
    // The curve before its sag, which only gravity and the fields give it.
    if (vs::Dot3(out.sag[0], out.sag[0]) + vs::Dot3(out.sag[1], out.sag[1]) + vs::Dot3(out.sag[2], out.sag[2]) +
            vs::Dot3(out.sag[3], out.sag[3]) >
        0.0f) {
        const Vector3f still[4] = {vs::Sub(f.p[0], out.sag[0]), vs::Sub(f.p[1], out.sag[1]),
                                   vs::Sub(f.p[2], out.sag[2]), vs::Sub(f.p[3], out.sag[3])};
        for (i32 i = 0; i < kSplineSamples; ++i)
            out.rest.push_back(SplinePointAt(still, static_cast<f32>(i) / (kSplineSamples - 1.0f)));
    }

    // fAge = t drives the interpolators (start value at C0/emitter, end value at
    // C3/tip); V = 1 − t (RE §4.6); tangent = the finite-diff curve direction
    // (spline elements carry no velocity, so the frame reads the geometry).
    out.noise.assign(kSplineSamples, Vector3f{0, 0, 0});
    out.tangents.resize(kSplineSamples);
    out.halfWidths.resize(kSplineSamples);
    out.twists.resize(kSplineSamples);
    out.colours.resize(kSplineSamples);
    // The shader widens and wobbles a spline in its emitter's space and places
    // it by the emitter's matrix (`Ribbon.fx:590`), its bone's scale with it.
    const f32 units = MaxRowLength(state_.transform);
    for (i32 i = 0; i < kSplineSamples; ++i) {
        const usize u = static_cast<usize>(i);
        const f32 t = static_cast<f32>(i) / (kSplineSamples - 1.0f);
        const auto posAt = [&](usize k) { return out.samples[k]; };
        const Vector3f tan = Sc2GeometryTangent(u, out.samples.size(), posAt);
        // Noise displacement (RE 4.3): a spline mutes near the head by t/edge
        // or, past 1 - edge, near the tip by (1-t)/edge. Present only when noise
        // was authored (which demotes the spline to Legacy but keeps the spline
        // geometry).
        if (s.HasNoise())
            out.noise[u] = whiteout::transform_normal(
                sc2::NoiseDisplacement(t, sc2_->splineAge, s.noiseAmplitude, s.noiseFrequency, s.noiseCoherence,
                                       s.noiseEdge, /*spline=*/true),
                state_.transform);
        out.tangents[u] = vs::SafeNormalize(tan, Vector3f{1, 0, 0});

        // The same interpolators the trail path runs, on the emitter's own keys
        // rather than an element's: a spline has no elements. The size wave is
        // folded into the keys, and the half-extent is size*0.25 (RE 4, A7) --
        // the binary halves TWICE and the spline has no head writer to have done
        // the first, so both halvings land here or the tube renders twice as
        // thick.
        // No twist: the spline simulator never writes the rotation lane (R2),
        // so the game reads what the pool last held; zero is the defensible
        // value.
        Sc2Keys keys;
        keys.size3 = {state_.sc2.size3.x + sizeWave, state_.sc2.size3.y + sizeWave,
                      state_.sc2.size3.z + sizeWave};
        for (i32 c = 0; c < ColorStop::kCount; ++c)
            keys.color3[c] = state_.sc2.color3[c];
        const Sc2Attributes attr =
            Sc2SampleAttributes(t, keys, s, kSplineSizeScale * units);
        out.twists[u] = attr.twist;
        out.halfWidths[u] = attr.size;
        // The alpha overlay wave rides on top of the interpolated alpha, as
        // Simulate_Spline applies it.
        out.colours[u] = {attr.color.x, attr.color.y, attr.color.z,
                          std::clamp(attr.color.w + alphaWave, 0.0f, 1.0f)};
    }
    return true;
}

i32 RibbonEmitter::BuildStripSplineSc2(const RibbonBuildContext& ctx,
                                       std::vector<M3WorldVertex>& out) const {
    if (state_.visibility <= 0.0f || sc2_->splineDead)
        return 0;
    const auto& s = desc_.sc2;
    Sc2SplineCurve curve;
    SplineCurveSc2(curve);

    // A spline takes Ribbon.fx's flattened frame branch (O12b): its section is
    // cross(T, up), not the up vector itself.
    const Sc2Section section = Sc2SectionFor(s, UsesSmoothFrame(s.simTechnique, true));
    std::vector<StripNode> strip(kSplineSamples);
    for (i32 i = 0; i < kSplineSamples; ++i) {
        const usize u = static_cast<usize>(i);
        StripNode n;
        n.pos = s.HasNoise() ? vs::Add(curve.samples[u], curve.noise[u]) : curve.samples[u];
        n.up = curve.up;
        n.tangent = curve.tangents[u];
        n.twist = curve.twists[u];
        n.size = curve.halfWidths[u];
        n.color = curve.colours[u];
        n.v = 1.0f - static_cast<f32>(i) / (kSplineSamples - 1.0f);
        n.heroes = s.heroesUv; // no twist, so UV 2's V is 1 (ribbon.fx:94)
        n.heroesV = {1.0f, 0.0f};
        strip[u] = n;
    }
    return EmitLocalSc2Strip(strip, section, ctx.cameraDir, s.innerRadius, state_.transform, out);
}

} // namespace whiteout::flakes::renderer::ribbon

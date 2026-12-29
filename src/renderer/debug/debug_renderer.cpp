#include "assets/sampler_asset_manager.h"
#include "assets/texture_asset_manager.h"
#include "constants.h"
#include "core/render_detail.h"
#include "core/tonemap_math.h"
#include "render_service.h"
#include "renderer/debug/debug_renderer.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_pipeline_impl.h"
#include "renderer/render_service_impl.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace whiteout::flakes::renderer::debug {

using namespace ::whiteout::flakes::renderer::model;
using namespace ::whiteout::flakes::renderer::assets;

bool DebugRenderer::CreateResources() {
    return CreateGridResources();
}

void DebugRenderer::DestroyResources() {
    images_.Release();
    auto* dev = rs_.Pipeline().Gfx();
    if (!dev)
        return;
    for (StreamVertexBuffer& buffer : lineBuffers_)
        buffer.Release(*dev);
    dev->Destroy(gridVB_);
    gridVB_ = gfx::BufferHandle::Invalid;
    gridVertCount_ = 0;
}

void DebugRenderer::EndFrame() {
    images_.EndFrame();
    if (gfx::IGFXDevice* dev = rs_.Pipeline().Gfx())
        for (StreamVertexBuffer& buffer : lineBuffers_)
            buffer.EndFrame(*dev);
}

bool DebugRenderer::CreateGridResources() {
    std::vector<LineVertex> lines;
    const f32 extent = 500.0f;
    const f32 step = 50.0f;
    Vector4f gridColor = {0.45f, 0.45f, 0.46f, 1.0f};
    Vector4f axisColorX = {0.75f, 0.2f, 0.2f, 1.0f};
    Vector4f axisColorY = {0.2f, 0.75f, 0.2f, 1.0f};
    // A host's own, where it set them. Held a little under full, as the two
    // above are: a line of the ground, not a handle.
    gridAxisX_ = rs_.Settings().GridAxisXColorRaw();
    gridAxisY_ = rs_.Settings().GridAxisYColorRaw();
    const auto hosted = [](u32 packed, Vector4f& out) {
        if (packed == RenderSettings::kOverlayColorUnset)
            return;
        constexpr f32 kHeld = 0.8f / 255.0f;
        out = {static_cast<f32>(packed & 0xFFu) * kHeld, static_cast<f32>((packed >> 8) & 0xFFu) * kHeld,
               static_cast<f32>((packed >> 16) & 0xFFu) * kHeld, 1.0f};
    };
    hosted(gridAxisX_, axisColorX);
    hosted(gridAxisY_, axisColorY);

    for (f32 v = -extent; v <= extent; v += step) {
        Vector4f c = (v == 0.0f) ? axisColorY : gridColor;
        lines.push_back({{v, -extent, 0.0f}, c});
        lines.push_back({{v, extent, 0.0f}, c});
        c = (v == 0.0f) ? axisColorX : gridColor;
        lines.push_back({{-extent, v, 0.0f}, c});
        lines.push_back({{extent, v, 0.0f}, c});
    }
    gridVertCount_ = (i32)lines.size();
    gridLines_.clear();
    for (const LineVertex& v : lines)
        gridLines_.push_back({v.position, v.color});

    gridVB_ = rs_.Pipeline().Gfx()->CreateBuffer(
        {
            .size = sizeof(LineVertex) * lines.size(),
            .usage = gfx::BufferUsage::Vertex,
        },
        lines.data());
    return gridVB_ != gfx::BufferHandle::Invalid;
}

void DebugRenderer::RenderGrid() {
    if (gridVB_ == gfx::BufferHandle::Invalid)
        return;
    if (gridAxisX_ != rs_.Settings().GridAxisXColorRaw() || gridAxisY_ != rs_.Settings().GridAxisYColorRaw()) {
        rs_.Pipeline().Gfx()->Destroy(gridVB_);
        gridVB_ = gfx::BufferHandle::Invalid;
        if (!CreateGridResources())
            return;
    }
    auto* cmd = rs_.Pipeline().Gfx()->GetImmediateContext();
    cmd->BindPipeline(rs_.Pipeline().CurrentLinePSO());
    const core::DisplayCurve curve = rs_.Pipeline().FrameDisplayCurve();
    const bool d4 = curve.kind == core::DisplayCurve::Kind::D4;
    if ((d4 || curve.kind == core::DisplayCurve::Kind::Sc2) && curve.exposure > 0.0f &&
        rs_.Pipeline().SceneIsTonemapped()) {
        // Every weather, and every light of StarCraft II's, has its own
        // exposure and grading. The ground is the viewer's, so it shows as
        // weather_default, or DefaultLight ungraded, would show it under them all.
        constexpr f32 kSc2DefaultExposure = 1.6f;
        const f32 exposure = (d4 ? core::kD4WeatherExposure : kSc2DefaultExposure) * rs_.Settings().GetTonemapExposure();
        std::vector<OverlayVertex> lines = gridLines_;
        Vector4f from{-1.0f, -1.0f, -1.0f, -1.0f};
        Vector4f to = from;
        for (OverlayVertex& v : lines) {
            if (v.color.x != from.x || v.color.y != from.y || v.color.z != from.z) {
                from = v.color;
                f32 rgb[3] = {from.x, from.y, from.z};
                if (d4) {
                    const f32 x[3] = {from.x * exposure, from.y * exposure, from.z * exposure};
                    core::D4Display(x, rgb);
                    for (f32& c : rgb)
                        c = core::detail::SrgbEncode(c);
                } else {
                    const f32 L = core::kSc2LumR * from.x + core::kSc2LumG * from.y + core::kSc2LumB * from.z;
                    for (f32& c : rgb)
                        c *= L > 0.0f ? core::Sc2Tonemap(L, 1, exposure, 1.0f) / L : 0.0f;
                }
                core::HdrClearColorFor(curve, rgb);
                to = {rgb[0], rgb[1], rgb[2], from.w};
            }
            v.color = to;
        }
        DrawWireLines(rs_.Pipeline().Gfx(), cmd, rs_.Pipeline().CbPerFrame(), BufferOf(LineList::Grid), lines,
                  rs_.Pipeline().LineRepeats());
        return;
    }
    cmd->BindVertexBuffer(0, gridVB_, sizeof(LineVertex));
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, rs_.Pipeline().CbPerFrame());
    const std::span<const gfx::Viewport> repeats = rs_.Pipeline().LineRepeats();
    if (repeats.empty())
        cmd->Draw(gridVertCount_, 0);
    for (const gfx::Viewport& at : repeats) {
        cmd->SetViewport(at);
        cmd->Draw(gridVertCount_, 0);
    }
}

void DebugRenderer::RenderCollisions() {
    DrawCollisionShapes(false);
}

void DebugRenderer::RenderPhysicsBodies() {
    DrawCollisionShapes(true);
}

void DebugRenderer::DrawCollisionShapes(bool physicsBodies) {
    // Shape plus the matrix that takes its vertices all the way to world space.
    // CollisionShape::transform is the node's *model-space* animated matrix, so
    // the owning actor's world matrix still has to be applied — without it an
    // attachment / PE1 child (or any actor the host has moved) draws its shapes
    // back at the scene origin instead of on the parent it rides.
    //
    // **`ScaledWorldTransform`, not `worldTransform`** — the same matrix the
    // geosets are drawn with. It carries the profile's WorldScale and the
    // source-space basis change, and model space is what both sides of this
    // multiply are expressed in. Warcraft III makes the two identical (scale 1,
    // no rebase), which is why the raw one stood for years; World of Warcraft's
    // scale is 100, so a `.phys` rig drawn through the unscaled matrix lands at
    // 1/100 size on a model rendered at full size — every shape inside a couple
    // of units of the origin. That reads on screen as a single green dot at the
    // model's feet, not as a scale error.
    struct ShapeDraw {
        const CollisionShape* shape;
        Matrix44f toWorld;
        Vector4f color;
    };

    // One colour per body kind. Dynamic is the one being debugged, so it keeps
    // the green the collision overlay has always used; kinematic is cold to read
    // as "driven, not simulated", and static is grey because nothing moves it.
    constexpr Vector4f kPlainColor = {0.0f, 1.0f, 0.3f, 1.0f};
    constexpr Vector4f kDynamicColor = {0.1f, 1.0f, 0.2f, 1.0f};
    constexpr Vector4f kKinematicColor = {0.25f, 0.6f, 1.0f, 1.0f};
    constexpr Vector4f kStaticColor = {0.7f, 0.7f, 0.7f, 1.0f};

    const auto& settings = rs_.Settings();
    std::vector<ShapeDraw> shapes;
    Matrix44f viewMat;
    {
        for (auto& [h, mi] : rs_.Scene().Actors().All()) {
            if (mi->parentVisibility <= 0.02f)
                continue;
            for (const auto& cs : mi->render.collisionShapes) {
                const auto kind = static_cast<CollisionBodyKind>(cs.bodyKind);
                // The two overlays partition the shape list rather than sharing
                // it: a physics body drawn under Collision Markers as well would
                // be two wireframes in two colours on the same capsule.
                if (physicsBodies == (kind == CollisionBodyKind::None))
                    continue;
                Vector4f color = kPlainColor;
                if (physicsBodies) {
                    switch (kind) {
                    case CollisionBodyKind::Dynamic:
                        if (!settings.ShowPhysicsDynamic())
                            continue;
                        color = kDynamicColor;
                        break;
                    case CollisionBodyKind::Kinematic:
                        if (!settings.ShowPhysicsKinematic())
                            continue;
                        color = kKinematicColor;
                        break;
                    default:
                        if (!settings.ShowPhysicsStatic())
                            continue;
                        color = kStaticColor;
                        break;
                    }
                }
                shapes.push_back({&cs, cs.transform * mi->ScaledWorldTransform(), color});
            }
        }
        if (shapes.empty())
            return;
        viewMat = rs_.Pipeline().FrameCamera().GetViewMatrix();
    }

    auto* cmd = rs_.Pipeline().Gfx()->GetImmediateContext();
    // Depth off. A collider sits inside the geometry it belongs to — a WoW
    // `.phys` capsule is *entirely* inside the limb it drives — so a
    // depth-tested wireframe of one is built, transformed, submitted, and then
    // hidden by the model wrapped around it. Indistinguishable on screen from
    // emitting no shapes at all, and the reason MDX never showed the problem:
    // its collision spheres enclose the model rather than sitting within it.
    cmd->BindPipeline(rs_.Pipeline().CurrentOverlayLinePSO());

    struct LV {
        Vector3f pos;
        Vector4f col;
    };

    std::vector<LV> lines;

    for (auto& sd : shapes) {
        const CollisionShape& cs = *sd.shape;
        const Vector4f& col = sd.color;

        // Vertices arrive in model space (the source folds the pivot in, see
        // CollisionShapeData), so sd.toWorld is the whole placement — adding
        // cs.pivot here would double-count it.
        auto pushLine = [&](const Vector3f& a, const Vector3f& b) {
            lines.push_back({whiteout::transform_point(a, sd.toWorld), col});
            lines.push_back({whiteout::transform_point(b, sd.toWorld), col});
        };
        auto emitCircle = [&](const Vector3f& c, f32 r, i32 axis) {
            const i32 segs = 24;
            for (i32 i = 0; i < segs; i++) {
                f32 a0 = (f32)i / segs * 6.28318530f;
                f32 a1 = (f32)(i + 1) / segs * 6.28318530f;
                f32 c0 = r * cosf(a0), s0 = r * sinf(a0);
                f32 c1 = r * cosf(a1), s1 = r * sinf(a1);
                Vector3f p0, p1;
                if (axis == 2) {
                    p0 = {c.x + c0, c.y + s0, c.z};
                    p1 = {c.x + c1, c.y + s1, c.z};
                } else if (axis == 1) {
                    p0 = {c.x + c0, c.y, c.z + s0};
                    p1 = {c.x + c1, c.y, c.z + s1};
                } else {
                    p0 = {c.x, c.y + c0, c.z + s0};
                    p1 = {c.x, c.y + c1, c.z + s1};
                }
                pushLine(p0, p1);
            }
        };

        if (cs.type == (i32)CollisionShapeType::Box) {
            Vector3f mn = cs.vmin, mx = cs.vmax;
            Vector3f corners[8] = {{mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z},
                                   {mn.x, mx.y, mn.z}, {mn.x, mn.y, mx.z}, {mx.x, mn.y, mx.z},
                                   {mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z}};
            i32 edges[24] = {0, 1, 1, 2, 2, 3, 3, 0, 4, 5, 5, 6,
                             6, 7, 7, 4, 0, 4, 1, 5, 2, 6, 3, 7};
            for (i32 i = 0; i < 24; i += 2)
                pushLine(corners[edges[i]], corners[edges[i + 1]]);
        } else if (cs.type == (i32)CollisionShapeType::Sphere) {
            emitCircle(cs.vmin, cs.radius, 0);
            emitCircle(cs.vmin, cs.radius, 1);
            emitCircle(cs.vmin, cs.radius, 2);
        } else if (cs.type == (i32)CollisionShapeType::Cylinder ||
                   cs.type == (i32)CollisionShapeType::Capsule) {
            // Both are two centres and a radius, and they differ only in what
            // closes the ends: flat for a cylinder, a hemisphere for a capsule.
            // That hemisphere is a whole radius of reach past the last ring, so
            // a capsule drawn as a cylinder reads as a collider that stops
            // short of the limb it actually covers.
            const bool capped = cs.type == (i32)CollisionShapeType::Capsule;
            Vector3f axisVec = {cs.vmax.x - cs.vmin.x, cs.vmax.y - cs.vmin.y,
                                cs.vmax.z - cs.vmin.z};
            f32 axisLen =
                std::sqrt(axisVec.x * axisVec.x + axisVec.y * axisVec.y + axisVec.z * axisVec.z);
            Vector3f axis = (axisLen > 1e-5f) ? Vector3f{axisVec.x / axisLen, axisVec.y / axisLen,
                                                         axisVec.z / axisLen}
                                              : Vector3f{0, 0, 1};
            Vector3f tmp = (std::abs(axis.z) < 0.9f) ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
            Vector3f u = {axis.y * tmp.z - axis.z * tmp.y, axis.z * tmp.x - axis.x * tmp.z,
                          axis.x * tmp.y - axis.y * tmp.x};
            f32 uLen = std::sqrt(u.x * u.x + u.y * u.y + u.z * u.z);
            if (uLen > 1e-5f) {
                u.x /= uLen;
                u.y /= uLen;
                u.z /= uLen;
            }
            Vector3f v = {axis.y * u.z - axis.z * u.y, axis.z * u.x - axis.x * u.z,
                          axis.x * u.y - axis.y * u.x};
            const i32 segs = 24;
            auto ringPt = [&](const Vector3f& c, f32 a) {
                f32 cs_ = cs.radius * cosf(a), sn_ = cs.radius * sinf(a);
                return Vector3f{c.x + u.x * cs_ + v.x * sn_, c.y + u.y * cs_ + v.y * sn_,
                                c.z + u.z * cs_ + v.z * sn_};
            };
            for (i32 i = 0; i < segs; i++) {
                f32 a0 = (f32)i / segs * 6.28318530f;
                f32 a1 = (f32)(i + 1) / segs * 6.28318530f;
                pushLine(ringPt(cs.vmin, a0), ringPt(cs.vmin, a1));
                pushLine(ringPt(cs.vmax, a0), ringPt(cs.vmax, a1));
            }
            for (i32 i = 0; i < 4; i++) {
                f32 a = (f32)i / 4 * 6.28318530f;
                pushLine(ringPt(cs.vmin, a), ringPt(cs.vmax, a));
            }
            if (capped) {
                // Half a circle per cap, in the two planes the four shaft lines
                // already sit in, so the caps close on lines that are drawn.
                auto arc = [&](const Vector3f& c, const Vector3f& side, const Vector3f& out) {
                    auto pt = [&](f32 a) {
                        const f32 cs_ = cs.radius * cosf(a), sn_ = cs.radius * sinf(a);
                        return Vector3f{c.x + side.x * cs_ + out.x * sn_,
                                        c.y + side.y * cs_ + out.y * sn_,
                                        c.z + side.z * cs_ + out.z * sn_};
                    };
                    for (i32 i = 0; i < segs / 2; i++) {
                        pushLine(pt((f32)i / (segs / 2) * 3.14159265f),
                                 pt((f32)(i + 1) / (segs / 2) * 3.14159265f));
                    }
                };
                const Vector3f back{-axis.x, -axis.y, -axis.z};
                arc(cs.vmin, u, back);
                arc(cs.vmin, v, back);
                arc(cs.vmax, u, axis);
                arc(cs.vmax, v, axis);
            }
        } else if (cs.type == (i32)CollisionShapeType::Hull) {
            // The `DMSE` edge list when the file has one, and the point cloud's own bounding
            // box when it does not — a hull with no usable connectivity still has to show
            // *something*, and where it is matters more than what shape it is.
            if (!cs.hullEdges.empty()) {
                for (usize i = 0; i + 1 < cs.hullEdges.size(); i += 2)
                    pushLine(cs.hullPoints[cs.hullEdges[i]], cs.hullPoints[cs.hullEdges[i + 1]]);
            } else if (!cs.hullPoints.empty()) {
                Vector3f mn = cs.hullPoints[0], mx = mn;
                for (const Vector3f& v : cs.hullPoints) {
                    mn = {std::min(mn.x, v.x), std::min(mn.y, v.y), std::min(mn.z, v.z)};
                    mx = {std::max(mx.x, v.x), std::max(mx.y, v.y), std::max(mx.z, v.z)};
                }
                Vector3f corners[8] = {{mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z},
                                       {mn.x, mx.y, mn.z}, {mn.x, mn.y, mx.z}, {mx.x, mn.y, mx.z},
                                       {mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z}};
                i32 edges[24] = {0, 1, 1, 2, 2, 3, 3, 0, 4, 5, 5, 6,
                                 6, 7, 7, 4, 0, 4, 1, 5, 2, 6, 3, 7};
                for (i32 i = 0; i < 24; i += 2)
                    pushLine(corners[edges[i]], corners[edges[i + 1]]);
            }
        } else if (cs.type == (i32)CollisionShapeType::Plane) {
            // Two opposite corners of an axis-aligned quad. The axis the two
            // corners agree on is the plane normal, so span the other two.
            const f32 mn[3] = {cs.vmin.x, cs.vmin.y, cs.vmin.z};
            const f32 mx[3] = {cs.vmax.x, cs.vmax.y, cs.vmax.z};
            const f32 d[3] = {std::abs(mx[0] - mn[0]), std::abs(mx[1] - mn[1]),
                              std::abs(mx[2] - mn[2])};
            const i32 n = (d[0] <= d[1] && d[0] <= d[2]) ? 0 : (d[1] <= d[2] ? 1 : 2);
            const i32 a0 = (n + 1) % 3, a1 = (n + 2) % 3;
            auto corner = [&](bool hi0, bool hi1) {
                f32 c[3] = {mn[0], mn[1], mn[2]};
                c[a0] = hi0 ? mx[a0] : mn[a0];
                c[a1] = hi1 ? mx[a1] : mn[a1];
                return Vector3f{c[0], c[1], c[2]};
            };
            const Vector3f p0 = corner(false, false), p1 = corner(true, false);
            const Vector3f p2 = corner(true, true), p3 = corner(false, true);
            pushLine(p0, p1);
            pushLine(p1, p2);
            pushLine(p2, p3);
            pushLine(p3, p0);
        }
    }

    if (lines.empty())
        return;

    {
        f32 aspect = (rs_.Pipeline().Height() > 0)
                         ? (f32)rs_.Pipeline().Width() / (f32)rs_.Pipeline().Height()
                         : 1.0f;
        render_detail::CbPerFrameDesc d;
        d.view = viewMat;
        d.projection = rs_.Pipeline().FrameCamera().ProjectionRH(aspect);
        d.lightColor = kCollisionLightColor;
        d.ambientColor = kCollisionAmbientColor;
        render_detail::WriteCbPerFrame(rs_.Pipeline().Gfx(), rs_.Pipeline().CbPerFrame(), d);
    }
    DrawWireLines(rs_.Pipeline().Gfx(), cmd, rs_.Pipeline().CbPerFrame(),
                  BufferOf(physicsBodies ? LineList::PhysicsBodies : LineList::Collisions), lines,
                  rs_.Pipeline().LineRepeats());
}

void DebugRenderer::RenderClothOverlay() {
    // A cloth's picture is its **constraint graph**, and the skinned mesh will
    // not show it: a cape hanging correctly and a cape that has collapsed into
    // a line both draw as a cape, and everything that separates them lives in
    // the links between particles. The pinned row and the colliders come along
    // because they are the two things that decide the rest — a cloth pinned to
    // the wrong particles hangs off nothing, and a cloth that passes through a
    // shoulder is missing the capsule, not the constraint.
    constexpr Vector4f kLinkColor = {1.0f, 0.55f, 0.15f, 1.0f};
    constexpr Vector4f kPinnedColor = {1.0f, 0.95f, 0.35f, 1.0f};
    constexpr Vector4f kColliderColor = {0.9f, 0.4f, 0.9f, 1.0f};
    // `PHCL.active` is a channel: 69 of the corpus's 392 cloth records key it,
    // and an inactive cloth is not stepped at all. Greyed rather than hidden,
    // because "not simulating" and "not built" are the two answers this overlay
    // exists to tell apart.
    constexpr Vector4f kInactiveColor = {0.45f, 0.45f, 0.45f, 1.0f};

    struct LV {
        Vector3f pos;
        Vector4f col;
    };
    std::vector<LV> lines;
    Matrix44f viewMat;
    {
        for (auto& [h, mi] : rs_.Scene().Actors().All()) {
            if (mi->parentVisibility <= 0.02f || mi->render.cloths.empty())
                continue;
            // The same matrix the geosets and the shape overlay use: model space
            // is what a particle's node origin is expressed in.
            const Matrix44f toWorld = mi->ScaledWorldTransform();
            for (const auto& cloth : mi->render.cloths) {
                const Vector4f linkCol = cloth.active ? kLinkColor : kInactiveColor;
                const Vector4f pinCol = cloth.active ? kPinnedColor : kInactiveColor;
                const auto& pts = cloth.particles;
                auto push = [&](const Vector3f& a, const Vector3f& b, const Vector4f& c) {
                    lines.push_back({whiteout::transform_point(a, toWorld), c});
                    lines.push_back({whiteout::transform_point(b, toWorld), c});
                };

                f32 meanLink = 0.0f;
                i32 linkCount = 0;
                for (usize i = 0; i + 1 < cloth.def.links.size(); i += 2) {
                    const usize a = cloth.def.links[i], b = cloth.def.links[i + 1];
                    if (a >= pts.size() || b >= pts.size())
                        continue;
                    push(pts[a], pts[b], linkCol);
                    const Vector3f d = {pts[b].x - pts[a].x, pts[b].y - pts[a].y,
                                        pts[b].z - pts[a].z};
                    meanLink += std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                    ++linkCount;
                }
                meanLink = linkCount > 0 ? meanLink / (f32)linkCount : 0.0f;

                // A cross per pinned particle, sized off the cloth's own link
                // length so it reads the same on a cape and on a banner.
                const f32 tick = meanLink > 0.0f ? meanLink * 0.25f : 0.02f;
                const usize pinned = std::min<usize>(cloth.def.pinnedCount, pts.size());
                for (usize i = 0; i < pinned; i++) {
                    const Vector3f& p = pts[i];
                    push({p.x - tick, p.y, p.z}, {p.x + tick, p.y, p.z}, pinCol);
                    push({p.x, p.y - tick, p.z}, {p.x, p.y + tick, p.z}, pinCol);
                    push({p.x, p.y, p.z - tick}, {p.x, p.y, p.z + tick}, pinCol);
                }

                // The colliders, in their own frames. A cloth capsule is
                // **tapered** — two end radii along local +X — so it is not the
                // shape the rigid-body overlay draws and does not go through it.
                for (usize c = 0; c < cloth.colliders.size() && c < cloth.def.colliders.size();
                     c++) {
                    const auto& cd = cloth.def.colliders[c];
                    const Matrix44f place = cloth.colliders[c] * toWorld;
                    auto pushLocal = [&](const Vector3f& a, const Vector3f& b) {
                        lines.push_back({whiteout::transform_point(a, place), kColliderColor});
                        lines.push_back({whiteout::transform_point(b, place), kColliderColor});
                    };
                    const f32 half = cd.length * 0.5f;
                    const i32 segs = 16;
                    auto ring = [&](f32 x, f32 r, f32 a) {
                        return Vector3f{x, r * cosf(a), r * sinf(a)};
                    };
                    for (i32 i = 0; i < segs; i++) {
                        const f32 a0 = (f32)i / segs * 6.28318530f;
                        const f32 a1 = (f32)(i + 1) / segs * 6.28318530f;
                        pushLocal(ring(-half, cd.radius0, a0), ring(-half, cd.radius0, a1));
                        pushLocal(ring(half, cd.radius1, a0), ring(half, cd.radius1, a1));
                    }
                    for (i32 i = 0; i < 4; i++) {
                        const f32 a = (f32)i / 4 * 6.28318530f;
                        pushLocal(ring(-half, cd.radius0, a), ring(half, cd.radius1, a));
                    }
                    // A hemisphere per end, in the two planes the side lines
                    // sit in. Both radii are drawn: a taper the overlay rounded
                    // off would hide exactly the collider that is too thin.
                    auto cap = [&](f32 x, f32 r, f32 dir, int plane) {
                        for (i32 i = 0; i < segs / 2; i++) {
                            auto pt = [&](f32 a) {
                                const f32 c0 = r * cosf(a), s0 = r * sinf(a);
                                return plane == 0 ? Vector3f{x + dir * s0, c0, 0.0f}
                                                  : Vector3f{x + dir * s0, 0.0f, c0};
                            };
                            pushLocal(pt((f32)i / (segs / 2) * 3.14159265f),
                                      pt((f32)(i + 1) / (segs / 2) * 3.14159265f));
                        }
                    };
                    cap(-half, cd.radius0, -1.0f, 0);
                    cap(-half, cd.radius0, -1.0f, 1);
                    cap(half, cd.radius1, 1.0f, 0);
                    cap(half, cd.radius1, 1.0f, 1);
                }
            }
        }
        if (lines.empty())
            return;
        viewMat = rs_.Pipeline().FrameCamera().GetViewMatrix();
    }

    auto* cmd = rs_.Pipeline().Gfx()->GetImmediateContext();
    // Depth off, for the reason the shape overlay gives: a cloth's particles sit
    // inside the mesh they drive.
    cmd->BindPipeline(rs_.Pipeline().CurrentOverlayLinePSO());
    {
        const f32 aspect = (rs_.Pipeline().Height() > 0)
                               ? (f32)rs_.Pipeline().Width() / (f32)rs_.Pipeline().Height()
                               : 1.0f;
        render_detail::CbPerFrameDesc d;
        d.view = viewMat;
        d.projection = rs_.Pipeline().FrameCamera().ProjectionRH(aspect);
        d.lightColor = kCollisionLightColor;
        d.ambientColor = kCollisionAmbientColor;
        render_detail::WriteCbPerFrame(rs_.Pipeline().Gfx(), rs_.Pipeline().CbPerFrame(), d);
    }
    DrawWireLines(rs_.Pipeline().Gfx(), cmd, rs_.Pipeline().CbPerFrame(), BufferOf(LineList::Cloth), lines,
                  rs_.Pipeline().LineRepeats());
}

void DebugRenderer::RenderLightMarkers() {
    struct MarkerLight {
        Vector3f worldPos;
        Vector3f worldDir;
        Vector3f diffuse;
        bool isDirectional;
        bool enabled;
    };
    std::vector<MarkerLight> lights;
    Matrix44f viewMat;
    {
        for (auto& [h, mi] : rs_.Scene().Actors().All()) {
            if (mi->parentVisibility <= 0.02f)
                continue;
            for (const auto& L : mi->render.activeLights) {
                // Same split the renderer uses: only Omni is positional, so an
                // Ambient light draws as a direction arrow, not a point marker
                // (its worldPos is never populated).
                const bool dir = (L.kind != FrameState::LightKind::Omni);
                lights.push_back(
                    {dir ? whiteout::transform_point(Vector3f{0, 0, 0}, mi->worldTransform)
                         : L.worldPos,
                     L.worldDir, L.diffuse, dir, L.enabled});
            }
        }
        if (lights.empty())
            return;
        viewMat = rs_.Pipeline().FrameCamera().GetViewMatrix();
    }

    auto* cmd = rs_.Pipeline().Gfx()->GetImmediateContext();
    // A light marker is a marker too — an M2 model light usually sits inside
    // the mesh it lights.
    cmd->BindPipeline(rs_.Pipeline().CurrentOverlayLinePSO());

    struct LV {
        Vector3f pos;
        Vector4f col;
    };
    std::vector<LV> verts;
    verts.reserve(lights.size() * 3 * 24 * 2 + lights.size() * 2);

    const f32 kMarkerRadius = 20.0f;
    const i32 kSegs = 24;
    for (const auto& m : lights) {
        Vector4f col = m.enabled
                           ? Vector4f{std::max(m.diffuse.x, 0.2f), std::max(m.diffuse.y, 0.2f),
                                      std::max(m.diffuse.z, 0.2f), 1.0f}
                           : Vector4f{0.25f, 0.25f, 0.25f, 1.0f};

        const Vector3f c = m.worldPos;
        for (i32 plane = 0; plane < 3; ++plane) {
            for (i32 i = 0; i < kSegs; ++i) {
                f32 a0 = (f32)i / kSegs * 6.28318530f;
                f32 a1 = (f32)(i + 1) / kSegs * 6.28318530f;
                f32 c0 = kMarkerRadius * std::cos(a0), s0 = kMarkerRadius * std::sin(a0);
                f32 c1 = kMarkerRadius * std::cos(a1), s1 = kMarkerRadius * std::sin(a1);
                Vector3f p0, p1;
                if (plane == 0) {
                    p0 = {c.x + c0, c.y + s0, c.z};
                    p1 = {c.x + c1, c.y + s1, c.z};
                } else if (plane == 1) {
                    p0 = {c.x + c0, c.y, c.z + s0};
                    p1 = {c.x + c1, c.y, c.z + s1};
                } else {
                    p0 = {c.x, c.y + c0, c.z + s0};
                    p1 = {c.x, c.y + c1, c.z + s1};
                }
                verts.push_back({p0, col});
                verts.push_back({p1, col});
            }
        }

        if (m.isDirectional) {
            Vector3f d = m.worldDir;
            f32 n = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            if (n > 1e-6f) {
                d = {d.x / n, d.y / n, d.z / n};
            } else {
                d = {0, 0, 1};
            }
            const f32 L = kMarkerRadius * 4.0f;
            Vector3f tip = {c.x - d.x * L, c.y - d.y * L, c.z - d.z * L};
            verts.push_back({c, col});
            verts.push_back({tip, col});
        }
    }

    if (verts.empty())
        return;

    {
        f32 aspect = (rs_.Pipeline().Height() > 0)
                         ? (f32)rs_.Pipeline().Width() / (f32)rs_.Pipeline().Height()
                         : 1.0f;
        render_detail::CbPerFrameDesc d;
        d.view = viewMat;
        d.projection = rs_.Pipeline().FrameCamera().ProjectionRH(aspect);
        render_detail::WriteCbPerFrame(rs_.Pipeline().Gfx(), rs_.Pipeline().CbPerFrame(), d);
    }
    DrawWireLines(rs_.Pipeline().Gfx(), cmd, rs_.Pipeline().CbPerFrame(), BufferOf(LineList::Lights), verts,
                  rs_.Pipeline().LineRepeats());
}

void DebugRenderer::RenderSceneOverlay() {
    const SceneOverlay& overlay = rs_.Scene().Overlay();
    if (overlay.Empty())
        return;

    auto* cmd = rs_.Pipeline().Gfx()->GetImmediateContext();
    {
        const f32 aspect = (rs_.Pipeline().Height() > 0)
                               ? (f32)rs_.Pipeline().Width() / (f32)rs_.Pipeline().Height()
                               : 1.0f;
        render_detail::CbPerFrameDesc d;
        d.view = rs_.Pipeline().FrameCamera().GetViewMatrix();
        d.projection = rs_.Pipeline().FrameCamera().ProjectionRH(aspect);
        render_detail::WriteCbPerFrame(rs_.Pipeline().Gfx(), rs_.Pipeline().CbPerFrame(), d);
    }

    // Depth-tested first, then the inverted pass, then the ones that ignore
    // depth: each list is meant to sit over the one before it. The two depth
    // passes do not overlap — `Greater` fails at the depth the first wrote —
    // so the order between them is about what a host layers, not about
    // double-drawing.
    //
    // Each tier's strokes go after its lines: `DrawWireLines` only uploads and
    // draws, so the topology is the pipeline's and the list is reused as is.
    //
    // The colours are display colours (scene_overlay.h). In an HDR scene the
    // tonemap follows, each takes the value the curve maps back onto it, as
    // the mesh overlay's marks do: written as they are, a state's colour came
    // out washed and a dimmed line hardly dimmer than a lit one.
    const bool tonemapped = rs_.Pipeline().SceneIsTonemapped();
    const core::DisplayCurve curve = rs_.Pipeline().FrameDisplayCurve();
    std::vector<OverlayVertex> mapped;
    const std::span<const gfx::Viewport> once;
    const std::span<const gfx::Viewport> repeats = rs_.Pipeline().LineRepeats();
    const auto draw = [&](gfx::PipelineHandle pso, LineList which, const std::vector<OverlayVertex>& list,
                          std::span<const gfx::Viewport> widen) {
        if (list.empty())
            return;
        cmd->BindPipeline(pso);
        if (!tonemapped || curve.exposure <= 0.0f) {
            DrawWireLines(rs_.Pipeline().Gfx(), cmd, rs_.Pipeline().CbPerFrame(), BufferOf(which), list, widen);
            return;
        }
        mapped = list;
        // A body's lines share one colour, so the last one's answer is usually
        // the next one's too.
        Vector4f from{-1.0f, -1.0f, -1.0f, -1.0f};
        Vector4f to = from;
        for (OverlayVertex& v : mapped) {
            if (v.color.x != from.x || v.color.y != from.y || v.color.z != from.z) {
                from = v.color;
                f32 rgb[3] = {from.x, from.y, from.z};
                core::HdrMarkColorFor(curve, rgb);
                to = {rgb[0], rgb[1], rgb[2], from.w};
            }
            v.color = {to.x, to.y, to.z, v.color.w};
        }
        DrawWireLines(rs_.Pipeline().Gfx(), cmd, rs_.Pipeline().CbPerFrame(), BufferOf(which), mapped, widen);
    };
    draw(rs_.Pipeline().CurrentLinePSO(), LineList::Front, overlay.Occluded(), repeats);
    draw(rs_.Pipeline().CurrentStrokePSO(), LineList::FrontStrokes, overlay.Strokes(OverlayDepth::Front), once);
    draw(rs_.Pipeline().CurrentBehindLinePSO(), LineList::Behind, overlay.Behind(), repeats);
    draw(rs_.Pipeline().CurrentBehindStrokePSO(), LineList::BehindStrokes, overlay.Strokes(OverlayDepth::Behind), once);
    draw(rs_.Pipeline().CurrentOverlayLinePSO(), LineList::Always, overlay.Always(), repeats);
    draw(rs_.Pipeline().CurrentOverlayStrokePSO(), LineList::AlwaysStrokes, overlay.Strokes(OverlayDepth::Always), once);
}

} // namespace whiteout::flakes::renderer::debug

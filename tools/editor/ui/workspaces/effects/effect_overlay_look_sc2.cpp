// The Effects overlay's StarCraft II Look (EDIT_MODE_SC2_EFFECTS_PLAN.md X5,
// D§6-§7): a `PAR_`'s particle at birth, at the size's mid time and at death,
// as the runtime builds it for this view, filled with its colour, its turn
// ticked; a model particle as its child is placed; and their handles.

#include "ui/workspaces/effects/effect_overlay.h"

#include "camera_project.h"
#include "edit/edit_session.h"
#include "edit/effect_look.h"
#include "renderer/scene_overlay.h"
#include "ui/workspaces/effects/effect_overlay_draw.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using effect_draw::kFaint;
using effect_draw::kGuide;
using effect_draw::kShape;

constexpr u32 kModelParticles = 0x400000u;

Vector3f Unit(const Vector3f& v) {
    const f32 length = v.length();
    return length > 1e-12f ? v * (1.0f / length) : Vector3f{0, 0, 0};
}

Vector3f RowOf(const Matrix44f& m, int r) {
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}


} // namespace

void EffectOverlay::BuildSc2Look(edit::EditSession& session, u32 node, const edit::Basis& s,
                                 const edit::Sc2Flight& flight, renderer::SceneOverlay& overlay,
                                 const tools::CameraProjection& projection, u32 tool, bool all,
                                 std::vector<Handle>& handles) {
    if ((tool != 4 && !all) || !sc2Stage_ || flight.lifetime <= 0.0f)
        return;
    const auto& p = std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload);
    edit::Sc2LookView view;
    view.frame = sc2Stage_->frame;
    view.hostUnit = unit_;
    view.worldToView = sc2Stage_->worldToView;
    view.basis = s;
    view.flight = flight;
    const std::array<edit::Sc2LookSample, 3> samples = edit::Sc2LookSamples(p, view);
    const bool active = tool == 4;
    const Vector4f colour = active ? kShape : kFaint;
    const u32 type = static_cast<u32>(p.instanceType);

    // A model particle's child, alive on the stage: its box is what Look poses.
    const bool child = sc2Stage_->child;
    const Matrix44f& childChain = sc2Stage_->childChain;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (usize i = 0; i < samples.size(); ++i) {
        const edit::Sc2LookSample& sample = samples[i];
        const auto& c = sample.corners;
        if (p.flags & kModelParticles) {
            // The child's box where the runtime places it, and its axes.
            const Matrix44f placed = childChain * sample.model;
            if (child) {
                const Vector3f lo = sc2Stage_->childMin, hi = sc2Stage_->childMax;
                Vector3f box[8];
                for (int k = 0; k < 8; ++k)
                    box[k] = transform_point({k & 1 ? hi.x : lo.x, k & 2 ? hi.y : lo.y, k & 4 ? hi.z : lo.z}, placed);
                static constexpr int kEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                                                      {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
                for (const auto& e : kEdges)
                    overlay.AddLine(box[e[0]], box[e[1]], colour);
            }
            const Vector3f at = RowOf(placed, 3);
            const f32 reach = child ? 0.5f * (sc2Stage_->childMax - sc2Stage_->childMin).length() : 1.0f;
            static const Vector4f kAxes[3] = {{0.9f, 0.3f, 0.3f, 1.0f}, {0.3f, 0.85f, 0.35f, 1.0f},
                                              {0.35f, 0.5f, 1.0f, 1.0f}};
            for (int r = 0; r < 3; ++r)
                overlay.AddLine(at, at + RowOf(placed, r) * reach, active ? kAxes[r] : kFaint);
        } else {
            // The quad as the shader lays it, filled with its colour and alpha.
            ImVec2 q[4];
            bool seen = true;
            for (usize k = 0; k < 4; ++k)
                seen = seen && tools::WorldToScreen(projection, c[k], &q[k]);
            if (seen && active) {
                const auto byte = [](f32 v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
                dl->AddQuadFilled(q[0], q[1], q[3], q[2],
                                  IM_COL32(byte(sample.colour.x), byte(sample.colour.y), byte(sample.colour.z),
                                           std::max(byte(sample.colour.w * 0.75f), 24)));
            }
            overlay.AddLine(c[0], c[1], colour);
            overlay.AddLine(c[1], c[3], colour);
            overlay.AddLine(c[3], c[2], colour);
            overlay.AddLine(c[2], c[0], colour);
            // Its turn: a tick from the centre to the top edge.
            overlay.AddLine(sample.centre, (c[0] + c[1]) * 0.5f, colour);
        }
    }
    // The flight the samples stand on, faint, when Flight is not drawing it.
    if (active)
        effect_draw::Polyline(overlay, edit::Sc2FlightPath(s, flight, 32), kGuide);
    if (!active)
        return;
    // A model particle's size scales its child: a handle on each box's far
    // corner. Its turn is the pose's, which no tick shows.
    if (p.flags & kModelParticles) {
        static constexpr Field kModelSizes[3] = {Field::Sc2LookSizeStart, Field::Sc2LookSizeMiddle,
                                                 Field::Sc2LookSizeEnd};
        for (u32 i = 0; child && i < 3; ++i) {
            const Matrix44f placed = childChain * samples[i].model;
            const Vector3f at = RowOf(placed, 3);
            const Vector3f corner = transform_point(sc2Stage_->childMax, placed);
            if (const f32 reach = (corner - at).length(); reach > 1e-6f) {
                Handle size{kModelSizes[i], corner};
                size.centre = at;
                size.across = Unit(corner - at);
                size.index = i;
                size.mark = Mark::Dot;
                handles.push_back(size);
                if (!dragging_) {
                    grabLookKey_[i] = (&p.sizeAnimation.initValue.x)[i];
                    grabLookReach_[i] = reach;
                }
            }
        }
        handles.push_back({Field::Sc2LookMid, RowOf(childChain * samples[1].model, 3), {}, false, Mark::Ring});
        return;
    }

    // ---- Handles: each sample's size at its corner and turn at its tick ----
    static constexpr Field kSizes[3] = {Field::Sc2LookSizeStart, Field::Sc2LookSizeMiddle, Field::Sc2LookSizeEnd};
    static constexpr Field kTurns[3] = {Field::Sc2LookTurnStart, Field::Sc2LookTurnMiddle, Field::Sc2LookTurnEnd};
    const Vector3f& sizes = p.sizeAnimation.initValue;
    const Vector3f& turns = p.rotationAnimation.initValue;
    for (u32 i = 0; i < 3; ++i) {
        const edit::Sc2LookSample& sample = samples[i];
        const auto& c = sample.corners;
        const f32 reach = (c[1] - sample.centre).length();
        if (reach <= 1e-6f)
            continue;
        Handle size{kSizes[i], c[1]};
        size.centre = sample.centre;
        size.across = Unit(c[1] - sample.centre);
        size.index = i;
        size.mark = Mark::Dot;
        handles.push_back(size);
        Handle turn{kTurns[i], (c[0] + c[1]) * 0.5f};
        turn.centre = sample.centre;
        turn.up = Unit(turn.at - sample.centre);
        turn.right = Unit(c[1] - c[0]);
        turn.index = i;
        turn.mark = Mark::Diamond;
        handles.push_back(turn);
        if (!dragging_) {
            grabLookKey_[i] = (&sizes.x)[i];
            grabLookReach_[i] = reach;
        }
    }
    // The size's mid: the middle sample, sliding along the flight.
    handles.push_back({Field::Sc2LookMid, samples[1].centre, {}, false, Mark::Ring});
    // Per instance type (D§6.2).
    const edit::Sc2LookSample& middle = samples[1];
    const auto& m = middle.corners;
    using T = wem::Sc2ParticleInstance;
    const T kind = p.instanceType;
    if (kind == T::Tail || kind == T::Trail) {
        // The tail's end: the edge farther back along the flight.
        const Vector3f back = Unit(edit::Sc2FlightStateAt(s, flight, middle.time).velocity) * -1.0f;
        const Vector3f top = (m[0] + m[1]) * 0.5f, bottom = (m[2] + m[3]) * 0.5f;
        const Vector3f end = (top - middle.centre).dot(back) > (bottom - middle.centre).dot(back) ? top : bottom;
        if (const f32 reach = (end - middle.centre).length(); reach > 1e-6f) {
            Handle tail{Field::Sc2LookTail, end};
            tail.centre = middle.centre;
            tail.across = Unit(end - middle.centre);
            tail.index = 3;
            tail.mark = Mark::Bar;
            tail.up = tail.across;
            handles.push_back(tail);
            if (!dragging_) {
                grabLookKey_[3] = p.tailLength;
                grabLookReach_[3] = reach;
            }
        }
    } else if (kind == T::FaceWorldDir || kind == T::SingleAxis || kind == T::TerrainOriented ||
               kind == T::TerrainDirOriented) {
        // The facing: an arrow along the angle, in the space the runtime reads it.
        const bool world = (p.additionalFlags & edit::kSc2WorldSpace) != 0;
        const Matrix44f& frame = sc2Stage_->frame;
        Vector3f dir = world ? p.instanceAngle : RowOf(frame, 0) * p.instanceAngle.x + RowOf(frame, 1) * p.instanceAngle.y +
                                                     RowOf(frame, 2) * p.instanceAngle.z;
        dir = Unit(dir);
        if (dir.length() > 0.5f) {
            const f32 length = std::max(3.0f * middle.size, tools::WorldSizeForPixels(projection, middle.centre, 40.0f));
            const Vector3f tip = middle.centre + dir * length;
            overlay.AddLine(middle.centre, tip, colour);
            Handle facing{Field::Sc2LookFacing, tip, {}, false, Mark::Arrow, {}, dir};
            facing.centre = middle.centre;
            facing.index = 3;
            handles.push_back(facing);
            if (!dragging_) {
                grabLookKey_[3] = std::max(p.instanceAngle.length(), 1e-6f);
                grabToLocal_ = world ? Matrix44f::identity() : Matrix44f::inverse(frame);
            }
        }
    } else if (kind == T::Pinned) {
        // The leading edge, at the particle: half width size times (1 + offset).
        const edit::Sc2LookSample& last = samples[2];
        const auto& e = last.corners;
        const Vector3f top = (e[0] + e[1]) * 0.5f, bottom = (e[2] + e[3]) * 0.5f;
        const bool topLeads = (top - last.centre).length() < (bottom - last.centre).length();
        const Vector3f lead = topLeads ? top : bottom;
        const Vector3f corner = topLeads ? e[1] : e[3];
        if (const f32 reach = (corner - lead).length(); reach > 1e-6f) {
            Handle offset{Field::Sc2LookOffset, corner};
            offset.centre = lead;
            offset.across = Unit(corner - lead);
            offset.index = 3;
            offset.mark = Mark::Dot;
            handles.push_back(offset);
            if (!dragging_) {
                grabLookKey_[3] = 1.0f + p.instanceDistance;
                grabLookReach_[3] = reach;
            }
        }
    }
}

} // namespace whiteout::flakes

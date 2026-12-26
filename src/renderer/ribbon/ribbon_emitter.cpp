#include "renderer/ribbon/ribbon_emitter.h"

#include "constants.h"
#include "sim_util.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace whiteout::flakes::renderer::ribbon {

f32 RibbonEmitter::SimLifespan() const {
    if (desc_.behavior.floorLifespan)
        return (std::max)(desc_.edgeLifespan, kRibbonMinLifespan);
    return desc_.edgeLifespan;
}

void RibbonEmitter::SetState(const RibbonState& st) {
    state_ = st;

    const Vector3f newPos = whiteout::transform_point(Vector3f{0, 0, 0}, st.transform);
    const Vector3f newDir = whiteout::transform_normal(Vector3f{0, 0, 1}, st.transform).normalized();
    const Vector3f up = whiteout::transform_normal(Vector3f{0, 1, 0}, st.transform);
    // World of Warcraft's width takes the bone's own scale (`0x1418D0720`).
    const Vector3f newVert = desc_.behavior.pointPerUpdate ? up : up.normalized();

    if (posSet_) {
        prevPos_ = currPos_;
        prevDir_ = currDir_;
        prevVertical_ = currVertical_;
    } else {
        prevPos_ = newPos;
        prevDir_ = newDir;
        prevVertical_ = newVert;
        accumEmission_ = 0;
        posSet_ = true;
    }
    currPos_ = newPos;
    currDir_ = newDir;
    currVertical_ = newVert;
}

bool RibbonEmitter::ShouldEmit(f32 dt) const {
    return posSet_ && IsEmitterVisible(state_.visibility) && dt > 0 && desc_.edgesPerSecond > 0;
}

void RibbonEmitter::SetDesc(const RibbonDesc& d) {
    desc_ = d;
    // The runtime block and the family selector are installed together, so
    // nothing downstream can find an SC2 desc without its clocks — or a WC3
    // emitter carrying them (R1/R8).
    if (desc_.family == RibbonDesc::Family::Sc2) {
        if (!sc2_)
            sc2_ = std::make_unique<Sc2Runtime>();
    } else {
        sc2_.reset();
    }
}

void RibbonEmitter::Update(f32 dt) {
    // One tick = the family's stage variants, and this is the only place the
    // family is read on the simulation side. Each arm is a whole tick rather
    // than a stage, so the selector is answered once instead of once per stage.
    switch (desc_.family) {
    case RibbonDesc::Family::Wc3:
        if (desc_.behavior.pointPerUpdate)
            TickWow(dt);
        else
            TickWc3(dt);
        return;
    case RibbonDesc::Family::Sc2:
        TickSc2(dt);
        return;
    }
}

void RibbonEmitter::TickWc3(f32 dt) {
    // The client's own order: retire, then emit, then move.
    TickCtx t;
    PrepWc3(t, dt);
    RetireWc3(t);
    EmitWc3(t);
    MoveWc3(t);
}

void RibbonEmitter::PrepWc3(TickCtx& t, f32 dt) {
    t.lifeSpan = SimLifespan();
    t.dt = ClampDeltaTime(dt);
    // Past a full lifespan nothing in the trail could survive, so it restarts
    // at the current pose.
    if (t.dt >= t.lifeSpan) {
        edges_.clear();
        prevPos_ = currPos_;
        prevDir_ = currDir_;
        prevVertical_ = currVertical_;
        accumEmission_ = 0;
        t.dt = 0;
    }
}

void RibbonEmitter::RetireWc3(const TickCtx& t) {
    const f32 oldest = t.lifeSpan - t.dt;
    edges_.erase(edges_.begin(),
                 std::find_if(edges_.begin(), edges_.end(),
                              [oldest](const RibbonElement& e) { return e.age < oldest; }));
}

RibbonElement RibbonEmitter::EdgeAtPose() const {
    // The record's half-widths are model units; the edges are renderer ones.
    // World of Warcraft's axis comes scaled.
    const f32 unit = desc_.behavior.pointPerUpdate ? 1.0f : state_.unitScale;
    const f32 above = state_.above * unit;
    const f32 below = state_.below * unit;
    RibbonElement e;
    e.top = {currPos_.x + currVertical_.x * above, currPos_.y + currVertical_.y * above,
             currPos_.z + currVertical_.z * above};
    e.bot = {currPos_.x - currVertical_.x * below, currPos_.y - currVertical_.y * below,
             currPos_.z - currVertical_.z * below};
    e.age = 0;
    e.byTick = true;
    return e;
}

void RibbonEmitter::EmitWc3(TickCtx& t) {
    const f32 dt = t.dt;
    if (ShouldEmit(dt)) {
        // The record's half-widths are model units; the edges are renderer ones.
        const f32 above = state_.above * state_.unitScale;
        const f32 below = state_.below * state_.unitScale;

        const f32 dx = currPos_.x - prevPos_.x;
        const f32 dy = currPos_.y - prevPos_.y;
        const f32 dz = currPos_.z - prevPos_.z;
        const f32 dist = sqrtf(dx * dx + dy * dy + dz * dz);

        const EmissionBurst burst =
            AdvanceEmissionCarry(accumEmission_, dt, desc_.edgesPerSecond);

        if (burst.count > 0) {
            const Vector3f prevDirS = {prevDir_.x * dist, prevDir_.y * dist, prevDir_.z * dist};
            const Vector3f currDirS = {currDir_.x * dist, currDir_.y * dist, currDir_.z * dist};

            // The four extremes the blend runs between: the previous and
            // current pose, each offset along its own vertical by the record's
            // half-widths.
            const auto offsetBy = [](const Vector3f& p, const Vector3f& up, f32 d) {
                return Vector3f{p.x + up.x * d, p.y + up.y * d, p.z + up.z * d};
            };
            const Vector3f above0 = offsetBy(prevPos_, prevVertical_, above);
            const Vector3f above1 = offsetBy(currPos_, currVertical_, above);
            const Vector3f below0 = offsetBy(prevPos_, prevVertical_, -below);
            const Vector3f below1 = offsetBy(currPos_, currVertical_, -below);

            // InterpEdge, operand for operand — the tangent scaling by
            // |curr-prev| and the order of the two products are the golden
            // contract, so this expression is transcribed, never simplified.
            const auto interpEdge = [&](const Vector3f& p0, const Vector3f& p1, f32 t,
                                        f32 omt) {
                return Vector3f{(p0.x + prevDirS.x * t) * omt + (p1.x - currDirS.x * omt) * t,
                                (p0.y + prevDirS.y * t) * omt + (p1.y - currDirS.y * omt) * t,
                                (p0.z + prevDirS.z * t) * omt + (p1.z - currDirS.z * omt) * t};
            };

            for (i32 i = 0; i < burst.count; ++i) {
                const f32 t = burst.Fraction(i + 1);
                const f32 omt = 1.0f - t;

                RibbonElement e;
                e.bot = interpEdge(below0, below1, t, omt);
                e.top = interpEdge(above0, above1, t, omt);
                e.age = -dt * t;
                edges_.push_back(e);
            }
        }

        // A head every frame, kept: the trail gains an edge per frame on top
        // of the rate's.
        edges_.push_back(EdgeAtPose());
        t.emittedHead = true;
    }
}

void RibbonEmitter::MoveWc3(const TickCtx& t) {
    const f32 dt = t.dt;
    // The head placed this frame is not aged.
    const usize updateEnd = edges_.size() - (t.emittedHead ? 1u : 0u);
    for (usize i = 0; i < updateEnd; ++i) {
        auto& e = edges_[i];
        // g*dt^2 + 2*g*age*dt == g*((age+dt)^2 - age^2), so the closed form is
        // z0 + g*t^2 — not the textbook 0.5*g*t^2. Halving it drifts by 2x.
        // Model units per second squared, like the half-widths above.
        const f32 g = desc_.gravity * state_.unitScale;
        const f32 fall = g * dt * dt + 2.0f * g * e.age * dt;
        e.top.z -= fall;
        e.bot.z -= fall;
        e.age += dt;
    }
}

namespace {

f32 Distance(const Vector3f& a, const Vector3f& b) {
    return (a - b).length();
}

/// Splitmix32's step, as a fraction of 1.
f32 NextUnit(u32& state) {
    state += 0x9E3779B9u;
    u32 z = state;
    z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
    z = (z ^ (z >> 13)) * 0xC2B2AE35u;
    return static_cast<f32>((z ^ (z >> 16)) >> 8) / 16777216.0f;
}

} // namespace

void RibbonEmitter::SeedUvOffsets(u32 seed) {
    for (usize k = 1; k < std::size(uvStart_); ++k) {
        uvStart_[k].x = NextUnit(seed);
        uvStart_[k].y = NextUnit(seed);
    }
    std::copy(std::begin(uvStart_), std::end(uvStart_), std::begin(uvOffset_));
}

void RibbonEmitter::LayPointWow() {
    const RibbonElement head = EdgeAtPose();
    if (!edges_.empty()) {
        const f32 yard = state_.unitScale;
        if (Distance(head.top, edges_.back().top) > kWowJumpDistance * yard) {
            edges_.clear(); // and lays nothing this update
            return;
        }
        // The client also spares the points of a straight run. They change
        // neither the strip's shape nor its mapping, so ours keeps them.
        const usize n = edges_.size();
        if (n >= 2 && edges_[n - 2].age < SimLifespan()) {
            const RibbonElement& kept = edges_[n - 2];
            const f32 reach = kWowPointDistance * yard;
            if (Distance(head.top, kept.top) <= reach && Distance(head.bot, kept.bot) <= reach)
                edges_.pop_back();
        }
    }
    edges_.push_back(head);
}

void RibbonEmitter::TickWow(f32 dt) {
    dt = (std::max)(dt, 0.0f);
    if (posSet_ && IsEmitterVisible(state_.visibility))
        LayPointWow();

    const f32 lifeSpan = SimLifespan();
    const f32 g = desc_.gravity * state_.unitScale;
    usize dead = 0;
    for (usize i = 0; i + 1 < edges_.size(); ++i) {
        RibbonElement& e = edges_[i];
        const f32 lift = g * dt * dt + 2.0f * g * e.age * dt; // z0 + g t^2
        e.top.z += lift;
        e.bot.z += lift;
        e.age += dt;
        dead += (e.age >= lifeSpan) ? 1u : 0u;
    }
    // The newest dead point stays: the strip ends between it and the next.
    if (dead > 1)
        edges_.erase(edges_.begin(), edges_.begin() + static_cast<std::ptrdiff_t>(dead - 1));

    const auto scroll = [dt](f32 rate, f32 at, f32 start) {
        return rate == 0.0f ? start : std::fmod(rate * dt + at, 1.0f);
    };
    for (usize k = 0; k < std::size(uvOffset_); ++k) {
        uvOffset_[k].x = scroll(state_.uvScroll[k].x, uvOffset_[k].x, uvStart_[k].x);
        uvOffset_[k].y = scroll(state_.uvScroll[k].y, uvOffset_[k].y, uvStart_[k].y);
    }
}
} // namespace whiteout::flakes::renderer::ribbon

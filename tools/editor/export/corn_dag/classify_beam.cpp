// A quad standing on one end (a beam, D§10.4): which end stays, and its far
// end's path from there as the law StarCraft II integrates.

#include "classifier.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace whiteout::flakes::corn_dag {

namespace {

using V3 = std::array<f64, 3>;

/// An end stays where it wanders no further than this of the quad's length
/// while the quad shows: the quad is held there, however the other goes.
constexpr f64 kStays = 0.25;
/// Under this drag, a second, the far end is at rest within a frame (e^-5 of
/// its launch left): none stiffer is tried.
constexpr f64 kStiffestDrag = 5.0 * kFramesPerSecond;
/// A quad no longer than this has no direction; a sum of weights or of
/// squares under it says nothing.
constexpr f64 kNoLength = 1e-9;
/// The quads point along the z where their mean direction's z is this long.
constexpr f64 kAlongZ = 0.999;

f64 Square(const V3& v) {
    return v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
}

/// One birth's far end over its life from where its other end is born, and
/// what the quad shows by then.
struct HeadPath {
    std::vector<f64> t, shows;
    std::vector<V3> y;
};

/// What a launch travels, and what a fall adds to it, by @p t under drag @p k.
std::pair<f64, f64> Travels(f64 k, f64 t) {
    const f64 launched = k > 0.0 ? (1.0 - std::exp(-k * t)) / k : t;
    return {launched, k > 0.0 ? (t - launched) / k : 0.5 * t * t};
}

/// The launch that carries @p head under drag @p k and a fall along z of
/// @p fall, by least squares over what shows.
V3 LaunchUnder(const HeadPath& head, f64 k, f64 fall) {
    V3 sum{};
    f64 square = 0.0;
    for (std::size_t i = 0; i < head.t.size(); ++i) {
        const auto [launched, fell] = Travels(k, head.t[i]);
        for (int axis = 0; axis < 3; ++axis)
            sum[axis] +=
                head.shows[i] * (head.y[i][axis] - (axis == 2 ? fall * fell : 0.0)) * launched;
        square += head.shows[i] * launched * launched;
    }
    if (square < kNoLength)
        return {};
    return {sum[0] / square, sum[1] / square, sum[2] / square};
}

/// Under drag @p k: the fall every head shares (with @p falls), each its own
/// launch, and how far they miss by, over the heads' own reach.
f64 LawUnder(const std::vector<HeadPath>& heads, f64 k, bool falls, f64& fall) {
    fall = 0.0;
    if (falls) {
        // Each head's z and the fall's basis, less what a launch of its own
        // would carry of them.
        f64 num = 0.0, den = 0.0;
        for (const HeadPath& head : heads) {
            f64 square = 0.0, carriedZ = 0.0, carriedFall = 0.0;
            for (std::size_t i = 0; i < head.t.size(); ++i) {
                const auto [launched, fell] = Travels(k, head.t[i]);
                square += head.shows[i] * launched * launched;
                carriedZ += head.shows[i] * head.y[i][2] * launched;
                carriedFall += head.shows[i] * fell * launched;
            }
            if (square < kNoLength)
                continue;
            for (std::size_t i = 0; i < head.t.size(); ++i) {
                const auto [launched, fell] = Travels(k, head.t[i]);
                const f64 left = head.y[i][2] - launched * carriedZ / square;
                const f64 basis = fell - launched * carriedFall / square;
                num += head.shows[i] * left * basis;
                den += head.shows[i] * basis * basis;
            }
        }
        fall = den > kNoLength ? num / den : 0.0;
    }
    f64 missed = 0.0, reached = 0.0;
    for (const HeadPath& head : heads) {
        const V3 launch = LaunchUnder(head, k, fall);
        for (std::size_t i = 0; i < head.t.size(); ++i) {
            const auto [launched, fell] = Travels(k, head.t[i]);
            for (int axis = 0; axis < 3; ++axis) {
                const f64 miss = head.y[i][axis] - launch[axis] * launched -
                                 (axis == 2 ? fall * fell : 0.0);
                missed += head.shows[i] * miss * miss;
                reached += head.shows[i] * head.y[i][axis] * head.y[i][axis];
            }
        }
    }
    return reached > kNoLength ? std::sqrt(missed / reached)
                               : std::numeric_limits<f64>::infinity();
}

} // namespace

struct LayerClassifier::QuadLife {
    std::vector<f64> t, shows;
    /// Its axis's ends, at −Axis0 and at +Axis0; its axis's direction, and how
    /// far a spheroid's or a capsule's cap reaches past each end along it.
    std::array<std::vector<V3>, 2> ends;
    std::vector<V3> way;
    std::vector<f64> cap;

    /// The far end's path as drawn, from where the end that stays is born set
    /// back by @p capBorn.
    HeadPath Head(bool staysLow, f64 capBorn) const {
        HeadPath head{t, shows, {}};
        const std::vector<V3>&stays = ends[staysLow ? 0 : 1], &far = ends[staysLow ? 1 : 0];
        const f64 outward = staysLow ? 1.0 : -1.0;
        for (std::size_t i = 0; i < t.size(); ++i) {
            V3 y{};
            for (int c = 0; c < 3; ++c)
                y[c] = (far[i][c] + outward * cap[i] * way[i][c]) -
                       (stays[0][c] - outward * capBorn * way[0][c]);
            head.y.push_back(y);
        }
        return head;
    }
};

// What a beam's quad shows by: an added one's brightest lane times its alpha,
// or alone where its alpha adds nothing; any other's alpha.
f64 LayerClassifier::Shows(const Fields& fields) const {
    const auto it = beamColour_.empty() ? fields.end() : fields.find(beamColour_);
    if (it == fields.end())
        return 1.0;
    const Lanes& colour = it->second.v;
    const f64 light = std::max({colour[0], colour[1], colour[2], 0.0});
    const f64 alpha = it->second.width > 3 ? std::max(colour[3], 0.0) : 1.0;
    return beamBlend_ == corn_read::Blend::Add          ? light * alpha
           : beamBlend_ == corn_read::Blend::NoAlphaAdd ? light
                                                        : alpha;
}

// A birth's quad over its life from @p born, stepped at 30 Hz as the runtime
// steps it.
bool LayerClassifier::QuadOf(const Fields& born, const Scene& from, u64 seed, f64 life,
                             QuadLife& quad) {
    Fields fields = born;
    Rng rng(seed);
    Scene step = from;
    const u32 steps = std::clamp<u32>(static_cast<u32>(life / kFrame), kLeastSteps, kMostSteps);
    for (u32 k = 0; k <= steps; ++k) {
        const f64 t = k * kFrame;
        step.dt = k == 0 ? 0.0 : kFrame;
        step.time = step.effectAge = t;
        fields["self.lifeRatio"] = Scalar(std::min(1.0, t / life));
        evolve_->Run(fields, step, rng);
        const auto place = fields.find(motion_.position), axis = fields.find(motion_.beam.axis);
        if (place == fields.end() || axis == fields.end())
            return false;
        const V3 along{axis->second.v[0], axis->second.v[1], axis->second.v[2]};
        const f64 length = std::sqrt(Square(along));
        const auto size =
            motion_.beam.cap.empty() ? fields.end() : fields.find(motion_.beam.cap);
        V3 low{}, high{}, way{};
        for (int c = 0; c < 3; ++c) {
            low[c] = place->second.v[c] - 0.5 * along[c];
            high[c] = place->second.v[c] + 0.5 * along[c];
            way[c] = length > kNoLength ? along[c] / length : 0.0;
        }
        quad.t.push_back(t);
        quad.shows.push_back(Shows(fields));
        quad.ends[0].push_back(low);
        quad.ends[1].push_back(high);
        quad.way.push_back(way);
        quad.cap.push_back(size != fields.end() && length > kNoLength ? size->second.v[0] : 0.0);
    }
    return true;
}

// The launch that carries a birth's far end, under the beam's law as read.
bool LayerClassifier::BeamLaunch(const Fields& born, const Scene& from, u64 seed, f64 life,
                                 std::array<f64, 3>& launch) {
    QuadLife quad;
    if (!std::isfinite(life) || !QuadOf(born, from, seed, life, quad))
        return false;
    launch = LaunchUnder(quad.Head(motion_.anchor > 0.0, motion_.beam.capBorn), motion_.drag,
                         motion_.gravity[2]);
    return true;
}

// An axial quad whose axis is a curve of its own, drawn about a centre that
// keeps one end where it is born (the Necropolis's pillar of light, Starfall's
// beams from the sky): StarCraft II's Pinned quad spans a particle's birth
// place and the particle, so the motion is read as the far end's from the end
// that stays. That end is the birth place; the far one is launched and, the
// quads along z, falls under an acceleration all share, the launch each
// birth's own by least squares over what shows. A quad born at a length gets
// there by a launch under a drag stiff enough to stop it within a frame, while
// its alpha is still coming up.
void LayerClassifier::ReadBeam() {
    // A quad that trails the point its velocity moves is a Trail already
    // (`ReadAnchor`).
    if (!evolve_ || !motion_.classified || !motion_.orbits.empty() || !motion_.calmed.empty() ||
        !motion_.anchorAxis.empty() || motion_.position.empty() || !options_.position.empty() ||
        lifetime_.infinite || born_.empty())
        return;
    // A record that steps by Euler has a launch this stiff cut to nothing
    // (`EulerCause`, `StepEuler`): one whose renderer sorts, below, and one
    // that kicks other layers, which it may come to lay as its trail.
    for (const corn_read::DagNode& node : evolve_->program().nodes)
        if (!node.object.empty() && node.name == "kick")
            return;
    // Every renderer draws the one quad: axial, about the drawn position, on
    // one axis.
    const corn_read::Renderer* drawn = nullptr;
    std::string axisField;
    for (const corn_read::Renderer& renderer : layer_.renderers) {
        if (!renderer.enabled)
            continue;
        std::string position;
        for (const corn_read::RendererInput& input : renderer.inputs)
            if (position.empty() && input.semantic == corn_read::kInputPosition &&
                input.additional.empty())
                position = input.field;
        const std::string axis = AxisField(renderer, 0);
        const bool sorts = renderer.blend == corn_read::Blend::Blend ||
                           renderer.blend == corn_read::Blend::BlendAdd;
        if (renderer.cls != corn_read::RendererClass::Billboard ||
            renderer.billboardMode < corn_read::kBillboardAxisQuad ||
            renderer.billboardMode > corn_read::kBillboardAxisCapsule || axis.empty() ||
            position != motion_.position || sorts ||
            (drawn != nullptr &&
             (axis != axisField || renderer.billboardMode != drawn->billboardMode)))
            return;
        if (drawn == nullptr) {
            drawn = &renderer;
            axisField = axis;
        }
    }
    if (drawn == nullptr)
        return;
    // An axis fixed for life is a SingleAxis quad's, one along the velocity a
    // tail's: neither needs an end pinned.
    const StreamReading* axis = nullptr;
    for (const StreamReading& stream : reading_.streams)
        if (stream.field == axisField)
            axis = &stream;
    if (axis == nullptr || axis->form == Form::Constant || axis->form == Form::Unclassified ||
        axis->alongScale != 0.0 || axis->alongLength != 0.0 || !axis->alongBy.empty())
        return;
    // A spheroid's or a capsule's caps reach its size past each end: its
    // width's, where it binds two extents and no size.
    const auto inputOf = [&](u32 semantic) {
        for (const corn_read::RendererInput& input : drawn->inputs)
            if (input.semantic == semantic && input.additional.empty())
                return input.field;
        return std::string();
    };
    motion_.beam = {};
    motion_.beam.axis = axisField;
    if (drawn->billboardMode != corn_read::kBillboardAxisQuad) {
        motion_.beam.cap = inputOf(corn_read::kInputSize);
        if (motion_.beam.cap.empty() && drawn->size2d)
            motion_.beam.cap = inputOf(corn_read::kInputSize2);
    }
    beamColour_.clear();
    for (const corn_read::RendererInput& input : drawn->inputs)
        if (input.additional == "Color")
            beamColour_ = input.field;
    beamBlend_ = drawn->blend;
    std::vector<QuadLife> quads;
    bool anyShows = false;
    f64 capBorn = 0.0;
    for (std::size_t birth = 0;
         birth < std::min<std::size_t>({born_.size(), options_.seeds, kPaths}); ++birth) {
        QuadLife quad;
        const f64 life = born_[birth].life;
        if (!std::isfinite(life) ||
            !QuadOf(born_[birth].fields, scene_, options_.seed ^ birth, life, quad)) {
            motion_.beam = {};
            return;
        }
        for (const f64 shows : quad.shows)
            anyShows = anyShows || shows > 0.0;
        capBorn += quad.cap.front();
        quads.push_back(std::move(quad));
    }
    if (!quads.empty())
        motion_.beam.capBorn = capBorn / static_cast<f64>(quads.size());
    // A colour that reads as nothing says nothing of when the quad shows.
    if (!anyShows) {
        beamColour_.clear();
        for (QuadLife& quad : quads)
            quad.shows.assign(quad.t.size(), 1.0);
    }
    // Which end stays: how far each wanders from where it is born against
    // the quad's length, over what shows. Of two that stay, the one that
    // wanders less, then the one at −Axis0.
    std::array<f64, 2> wandered{};
    f64 lengthSquare = 0.0, shown = 0.0;
    for (const QuadLife& quad : quads)
        for (std::size_t i = 0; i < quad.t.size(); ++i) {
            for (std::size_t end = 0; end < 2; ++end) {
                const V3 &at = quad.ends[end][i], &born = quad.ends[end][0];
                wandered[end] +=
                    quad.shows[i] * Square({at[0] - born[0], at[1] - born[1], at[2] - born[2]});
            }
            const V3 &low = quad.ends[0][i], &high = quad.ends[1][i], &way = quad.way[i];
            const f64 caps = 2.0 * quad.cap[i];
            lengthSquare += quad.shows[i] * Square({high[0] - low[0] + caps * way[0],
                                                    high[1] - low[1] + caps * way[1],
                                                    high[2] - low[2] + caps * way[2]});
            shown += quad.shows[i];
        }
    if (shown < kNoLength || lengthSquare < kNoLength * shown) {
        motion_.beam = {};
        return;
    }
    const f64 length = std::sqrt(lengthSquare / shown);
    const std::array<f64, 2> wander{std::sqrt(wandered[0] / shown),
                                    std::sqrt(wandered[1] / shown)};
    const auto stays = [&](std::size_t end) { return wander[end] <= kStays * length; };
    if (!stays(0) && !stays(1)) {
        motion_.beam = {};
        return;
    }
    const bool staysLow = stays(0) && (!stays(1) || wander[0] <= wander[1]);
    std::vector<HeadPath> heads;
    V3 way{};
    f64 rows = 0.0;
    for (const QuadLife& quad : quads) {
        heads.push_back(quad.Head(staysLow, motion_.beam.capBorn));
        for (const V3& y : heads.back().y)
            if (const f64 reach = std::sqrt(Square(y)); reach > kNoLength) {
                for (int c = 0; c < 3; ++c)
                    way[c] += y[c] / reach;
                rows += 1.0;
            }
    }
    const bool falls = rows > 0.0 && std::abs(way[2]) >= kAlongZ * rows;
    // The drag: none, then from the least to the stiffest, then the bracket
    // about the best cut by the golden section.
    f64 fall = 0.0, drag = 0.0;
    f64 error = LawUnder(heads, 0.0, falls, fall);
    f64 best = error, bestDrag = 0.0;
    for (f64 k = kLeastDrag; k < kStiffestDrag * kDragStep; k *= kDragStep) {
        const f64 tried = std::min(k, kStiffestDrag);
        f64 triedFall = 0.0;
        if (const f64 miss = LawUnder(heads, tried, falls, triedFall); miss < best) {
            best = miss;
            bestDrag = tried;
        }
    }
    if (bestDrag > 0.0) {
        f64 lo = bestDrag / kDragStep, hi = std::min(bestDrag * kDragStep, kStiffestDrag);
        for (int i = 0; i < kDragCuts; ++i) {
            const f64 a = lo + (hi - lo) * kGoldenLow, b = lo + (hi - lo) * kGoldenHigh;
            f64 fallA = 0.0, fallB = 0.0;
            if (LawUnder(heads, a, falls, fallA) < LawUnder(heads, b, falls, fallB))
                hi = b;
            else
                lo = a;
        }
        drag = 0.5 * (lo + hi);
        error = LawUnder(heads, drag, falls, fall);
        if (error > best) {
            drag = bestDrag;
            error = LawUnder(heads, drag, falls, fall);
        }
    }
    if (!std::isfinite(error)) {
        motion_.beam = {};
        return;
    }
    motion_.beam.error = error;
    motion_.beam.drift = wander[staysLow ? 0 : 1] / length;
    motion_.anchorAxis = axisField;
    motion_.anchor = staysLow ? 0.5 : -0.5;
    motion_.velocity.clear();
    motion_.pathRead = true;
    motion_.pathError = error;
    motion_.drag = drag;
    motion_.gravity = {0.0, 0.0, fall};
    motion_.exact = true;
    motion_.constantVelocity = false;
    motion_.drags.clear();
    motion_.accelerations.clear();
    motion_.why.clear();
}

} // namespace whiteout::flakes::corn_dag

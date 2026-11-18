// A vector stream along the velocity (a billboard's axis, P1.13), and the
// quad it draws against the point the velocity moves (D§10.4).

#include "classifier.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::corn_dag {

namespace {

/// A length is one along the velocity, row to row, within this of the larger;
/// an axis is on the velocity where what stands off it is under this of its
/// length, read as `kLeastLength` at the least.
constexpr f64 kAlongTolerance = 1e-4;
constexpr f64 kLeastLength = 1e-6;
/// A squared speed, a scalar or a facing under this is none: it says nothing.
constexpr f64 kNothing = 1e-12;
/// An axis longer than this is one, which a still particle cannot carry.
constexpr f64 kNoLength = 1e-9;
/// The velocity is nudged by half its length, or of this where it is still.
constexpr f64 kLeastNudge = 1e-3;
/// What the nudge moves by less than this, squared, did not move.
constexpr f64 kNoMove = 1e-18;
/// The place moves by one offset times what the axis moves by, within this.
constexpr f64 kAnchorTolerance = 1e-4;
/// A quad trails the point the velocity moves where its `ahead` is between
/// these, about −½.
constexpr f64 kTrailsLeast = -0.25, kTrailsMost = -0.75;

} // namespace

// A vector stream against the velocity state, row by row (P1.13): on v's
// direction, its length one multiple of |v|, a constant, or a multiple of
// a scalar stream (the size), with or without |v|. A row where both are
// zero says nothing; a still particle with an axis is none of them.
void LayerClassifier::ReadAlong() {
    if (!motion_.velocity.empty())
        for (StreamReading& stream : reading_.streams) {
            if (stream.width != 3 || stream.field == motion_.velocity ||
                stream.field == motion_.position || (stream.depends & kUnsupported) != 0)
                continue;
            struct By {
                std::string field;
                bool plain = true, speed = true;
                f64 plainFactor = 0.0, speedFactor = 0.0;
            };
            std::vector<By> scalars;
            for (const StreamReading& other : reading_.streams)
                if (other.width == 1 && other.field != stream.field)
                    scalars.push_back({other.field});
            bool scale = true, length = true, seen = false, along = true;
            f64 firstScale = 0.0, firstLength = 0.0;
            std::vector<std::array<f64, 3>> rows;
            const auto anyStands = [&] {
                bool stands = scale || length || along;
                for (const By& by : scalars)
                    stands = stands || by.plain || by.speed;
                return stands;
            };
            for (std::size_t i = 0; i < born_.size() && anyStands(); ++i) {
                Particle particle = born_[i];
                const f64 life = std::isfinite(particle.life) ? particle.life : kAgelessLife;
                Rng rng(options_.seed ^ (kStepSalt + i));
                const auto noneStands = [&] {
                    scale = length = along = false;
                    for (By& by : scalars)
                        by.plain = by.speed = false;
                };
                const auto same = [](f64 a, f64 b) {
                    return std::abs(a - b) <= kAlongTolerance * std::max(std::abs(a), std::abs(b));
                };
                for (std::size_t k = 0; k < lifeGrid_.size() && anyStands(); ++k) {
                    particle.fields["self.lifeRatio"] = Scalar(lifeGrid_[k]);
                    Scene step = scene_;
                    step.dt = k == 0 ? 0.0 : life * (lifeGrid_[k] - lifeGrid_[k - 1]);
                    step.time = step.effectAge = life * lifeGrid_[k];
                    if (evolve_)
                        evolve_->Run(particle.fields, step, rng);
                    const auto axisAt = particle.fields.find(stream.field);
                    const auto velocityAt = particle.fields.find(motion_.velocity);
                    if (axisAt == particle.fields.end() || velocityAt == particle.fields.end()) {
                        noneStands();
                        break;
                    }
                    const Lanes& axis = axisAt->second.v;
                    const Lanes& velocity = velocityAt->second.v;
                    const f64 speedSquared = velocity[0] * velocity[0] + velocity[1] * velocity[1] +
                                             velocity[2] * velocity[2];
                    const f64 axisLength =
                        std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
                    if (speedSquared < kNothing) {
                        if (axisLength > kNoLength)
                            noneStands();
                        continue;
                    }
                    const f64 scaleHere =
                        (axis[0] * velocity[0] + axis[1] * velocity[1] + axis[2] * velocity[2]) /
                        speedSquared;
                    f64 offLine = 0.0;
                    for (int c = 0; c < 3; ++c)
                        offLine += (axis[c] - scaleHere * velocity[c]) *
                                   (axis[c] - scaleHere * velocity[c]);
                    if (std::sqrt(offLine) > kAlongTolerance * std::max(axisLength, kLeastLength)) {
                        noneStands();
                        break;
                    }
                    // The signed length: negative behind the velocity.
                    const f64 signedLength = scaleHere < 0.0 ? -axisLength : axisLength;
                    const f64 speed = std::sqrt(speedSquared);
                    if (!seen) {
                        firstScale = scaleHere;
                        firstLength = signedLength;
                    }
                    scale = scale && same(scaleHere, firstScale);
                    length = length && same(signedLength, firstLength);
                    for (By& by : scalars) {
                        const auto byAt = particle.fields.find(by.field);
                        const f64 byValue = byAt == particle.fields.end() ? 0.0 : byAt->second.v[0];
                        if (std::abs(byValue) < kNothing) {
                            if (axisLength > kNoLength)
                                by.plain = by.speed = false;
                            continue;
                        }
                        const f64 factor = signedLength / byValue, bySpeed = factor / speed;
                        if (!seen) {
                            by.plainFactor = factor;
                            by.speedFactor = bySpeed;
                        }
                        by.plain = by.plain && same(factor, by.plainFactor);
                        by.speed = by.speed && same(bySpeed, by.speedFactor);
                    }
                    if (i < options_.seeds)
                        rows.push_back({lifeGrid_[k], scaleHere, speed});
                    seen = true;
                }
            }
            if (!seen)
                continue;
            if (scale && firstScale != 0.0) {
                stream.alongScale = firstScale;
            } else if (length && firstLength != 0.0) {
                stream.alongLength = firstLength;
            } else {
                for (const By& by : scalars)
                    if ((by.plain && by.plainFactor != 0.0) ||
                        (by.speed && by.speedFactor != 0.0)) {
                        stream.alongBy = by.field;
                        stream.alongBySpeed = !by.plain;
                        stream.alongScale = by.plain ? by.plainFactor : by.speedFactor;
                        break;
                    }
                if (stream.alongBy.empty() && along)
                    stream.alongRows = std::move(rows);
            }
        }
}

// An axial quad's centre against the point the velocity moves (D§10.4):
// the drawn position is that point plus c times the axis. At dt 0 the
// step moves nothing by the velocity, so a nudge of the velocity moves
// the drawn position by c times what it moves the axis, at every life
// fraction. Its `ahead` is c along v; near −½ the quad trails the point
// (the Ascended Light's rays start at their emitter), and the motion is
// read at the point when every billboard draws such a quad.
void LayerClassifier::ReadAnchor() {
    if (!motion_.velocity.empty() && !motion_.pathRead && evolve_) {
        using V3 = std::array<f64, 3>;
        const auto dot = [](const V3& a, const V3& b) {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        };
        const auto offsetOf = [&](const std::string& position, const std::string& axis, f64& offset,
                                  f64& sign) {
            bool seen = false;
            sign = 0.0;
            for (std::size_t birth = 0; birth < std::min<std::size_t>(born_.size(), kFewBirths);
                 ++birth)
                for (const f64 life : {0.0, 0.5, 1.0}) {
                    std::array<V3, 2> places{}, axes{};
                    V3 velocity{};
                    for (int j = 0; j < 2; ++j) {
                        Fields fields = born_[birth].fields;
                        const auto held = fields.find(motion_.velocity);
                        if (held == fields.end())
                            return false;
                        if (j == 0)
                            velocity = {held->second.v[0], held->second.v[1], held->second.v[2]};
                        const f64 nudge =
                            0.5 * std::max(kLeastNudge, std::sqrt(dot(velocity, velocity)));
                        for (int k = 0; k < 3 && j == 1; ++k)
                            held->second.v[k] += nudge * kNudge[k];
                        fields["self.lifeRatio"] = Scalar(life);
                        Rng rng(options_.seed ^ birth);
                        Scene step = scene_;
                        step.dt = 0.0;
                        step.time = step.effectAge =
                            life *
                            (std::isfinite(born_[birth].life) ? born_[birth].life : kAgelessLife);
                        evolve_->Run(fields, step, rng);
                        const auto placeAt = fields.find(position), axisAt = fields.find(axis);
                        if (placeAt == fields.end() || axisAt == fields.end())
                            return false;
                        places[j] = {placeAt->second.v[0], placeAt->second.v[1],
                                     placeAt->second.v[2]};
                        axes[j] = {axisAt->second.v[0], axisAt->second.v[1], axisAt->second.v[2]};
                    }
                    V3 placeMoved{}, axisMoved{};
                    for (int k = 0; k < 3; ++k) {
                        placeMoved[k] = places[1][k] - places[0][k];
                        axisMoved[k] = axes[1][k] - axes[0][k];
                    }
                    const f64 axisMovedSq = dot(axisMoved, axisMoved),
                              placeMovedSq = dot(placeMoved, placeMoved);
                    if (axisMovedSq < kNoMove) {
                        if (placeMovedSq > kNoMove)
                            return false;
                        continue;
                    }
                    const f64 here = dot(placeMoved, axisMoved) / axisMovedSq;
                    f64 offLine = 0.0;
                    for (int k = 0; k < 3; ++k)
                        offLine += (placeMoved[k] - here * axisMoved[k]) *
                                   (placeMoved[k] - here * axisMoved[k]);
                    if (std::sqrt(offLine) >
                            kAnchorTolerance * (std::sqrt(placeMovedSq) + std::sqrt(axisMovedSq)) ||
                        (seen && std::abs(here - offset) >
                                     kAnchorTolerance * std::max(1.0, std::abs(offset))))
                        return false;
                    offset = here;
                    seen = true;
                    // The axis's sign against v, one for every probe.
                    if (const f64 facing = dot(axes[0], velocity); std::abs(facing) > kNothing) {
                        if (sign != 0.0 && (facing > 0.0) != (sign > 0.0))
                            return false;
                        sign = facing > 0.0 ? 1.0 : -1.0;
                    }
                }
            return seen && sign != 0.0;
        };
        bool everyAxial = true;
        for (const corn_read::Renderer& renderer : layer_.renderers) {
            if (!renderer.enabled || renderer.cls != corn_read::RendererClass::Billboard)
                continue;
            const std::string axisField = AxisField(renderer, 0);
            StreamReading* axis = nullptr;
            for (StreamReading& stream : reading_.streams)
                if (!axisField.empty() && stream.field == axisField)
                    axis = &stream;
            std::string position;
            for (const corn_read::RendererInput& input : renderer.inputs)
                if (position.empty() && input.semantic == corn_read::kInputPosition &&
                    input.additional.empty())
                    position = input.field;
            const bool along =
                axis != nullptr && (axis->alongScale != 0.0 || axis->alongLength != 0.0 ||
                                    !axis->alongBy.empty() || !axis->alongRows.empty());
            if (renderer.billboardMode < corn_read::kBillboardAxisQuad ||
                renderer.billboardMode > corn_read::kBillboardAxisCapsule || !along ||
                position.empty()) {
                everyAxial = false;
                continue;
            }
            f64 offset = 0.0, sign = 0.0;
            if (!offsetOf(position, axis->field, offset, sign)) {
                everyAxial = false;
                continue;
            }
            axis->ahead = offset * sign;
            // A spheroid's or a capsule's caps reach a size past each end, so
            // only a plain axis quad trails its point by half its length.
            everyAxial = everyAxial && renderer.billboardMode == corn_read::kBillboardAxisQuad;
            if (everyAxial && motion_.anchorAxis.empty() && position == motion_.position &&
                axis->ahead <= kTrailsLeast && axis->ahead >= kTrailsMost) {
                motion_.anchorAxis = axis->field;
                motion_.anchor = offset;
            }
        }
        if (!everyAxial) {
            motion_.anchorAxis.clear();
            motion_.anchor = 0.0;
        }
    }
}

} // namespace whiteout::flakes::corn_dag

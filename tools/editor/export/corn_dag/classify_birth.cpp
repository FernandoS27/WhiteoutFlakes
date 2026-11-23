// Each particle at birth: where it is and what moves it, the shape behind
// its place, and the frame it is born in.

#include "classifier.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::corn_dag {

namespace {

/// A map's entry over this feeds the position.
constexpr f64 kFeeds = 1e-9;
/// The emitter turned about z, radians, and moved, for the frame a birth
/// keeps; and how long a birth is stepped with it so, on draws seeded with
/// `kTurnedSalt`.
constexpr f64 kTurn = 0.7;
constexpr std::array<f64, 3> kMove{0.3, -0.2, 0.1};
constexpr f64 kTurnedStep = 0.25;
constexpr u64 kTurnedSalt = 0x5EEDull;
/// The step's emitter also tilted about x, radians: a lift along z turns
/// with a bone that leans (the Skeleton Mage's staff) or keeps the world's.
constexpr f64 kTilt = 0.5;
/// An axis no longer than this has no direction a cap reaches along.
constexpr f64 kNoAxis = 1e-9;

using Turn = std::array<std::array<f64, 3>, 3>;

std::array<f64, 3> Turned(const Turn& r, const std::array<f64, 3>& x) {
    return {r[0][0] * x[0] + r[0][1] * x[1] + r[0][2] * x[2],
            r[1][0] * x[0] + r[1][1] * x[1] + r[1][2] * x[2],
            r[2][0] * x[0] + r[2][1] * x[1] + r[2][2] * x[2]};
}

/// Why a birth's draw has no form: more than one draw spans it.
constexpr const char* kRankAboveOne = "a birth draw of rank above one";

/// @p births' vectors as @p stream's form: the same for all, one draw's line,
/// or neither.
void ReadAsDraw(StreamReading& stream, const std::vector<Lanes>& births, f64 tolerance) {
    stream.why.clear();
    stream.form = Form::Unclassified;
    if (births.empty())
        return;
    bool constant = true;
    for (const Lanes& velocity : births)
        constant = constant && Close(velocity, births[0], 3, tolerance);
    if (constant) {
        stream.form = Form::Constant;
        stream.lo = stream.hi = births[0];
    } else if (AffineInOne(births, 3, kFitTolerance, stream.lo, stream.hi)) {
        stream.form = Form::AffineRandom;
    } else {
        stream.why = kRankAboveOne;
    }
}

void ReadAsDraw(StreamReading& stream, const std::vector<std::array<f64, 3>>& births,
                f64 tolerance) {
    std::vector<Lanes> lanes;
    for (const std::array<f64, 3>& birth : births)
        lanes.push_back({birth[0], birth[1], birth[2], 0.0});
    ReadAsDraw(stream, lanes, tolerance);
}

} // namespace

// The drawn position, at the point the velocity moves when it is anchored: a
// beam's at the end it stands on, set back by its births' mean cap.
bool LayerClassifier::PlaceOf(const Fields& fields, std::array<f64, 3>& place) const {
    const auto it = fields.find(motion_.position);
    if (it == fields.end())
        return false;
    place = {it->second.v[0], it->second.v[1], it->second.v[2]};
    if (const auto axis =
            motion_.anchorAxis.empty() ? fields.end() : fields.find(motion_.anchorAxis);
        axis != fields.end()) {
        f64 reach = motion_.anchor;
        if (motion_.beam.capBorn > 0.0) {
            const Lanes& along = axis->second.v;
            const f64 length =
                std::sqrt(along[0] * along[0] + along[1] * along[1] + along[2] * along[2]);
            if (length > kNoAxis)
                reach += std::copysign(motion_.beam.capBorn / length, motion_.anchor);
        }
        for (int k = 0; k < 3; ++k)
            place[k] -= reach * axis->second.v[k];
    }
    return true;
}

// Each particle at birth, with the emitter at the origin: the drawn
// position (the shape) and the velocity state, after the evolve that
// runs at life 0 with dt 0; with @p rate, what the field moves by then.
StreamReading LayerClassifier::BirthOf(const std::string& field, bool rate) {
    StreamReading stream;
    stream.field = rate ? std::string() : field;
    if (field.empty())
        return stream;
    std::vector<Lanes> births;
    for (std::size_t i = 0; i < born_.size(); ++i) {
        if (rate) {
            std::array<f64, 3> moves{};
            if (!RateAtBirth(born_[i].fields, scene_, options_.seed ^ (kStepSalt + i), field,
                             moves)) {
                stream.why = "not a field of the particle";
                return stream;
            }
            births.push_back({moves[0], moves[1], moves[2], 0.0});
            stream.width = 3;
            continue;
        }
        Particle particle = born_[i];
        Rng rng(options_.seed ^ (kStepSalt + i));
        Scene step = scene_;
        step.dt = 0.0;
        if (evolve_ && evolve_->program().StoreOf(field) >= 0)
            evolve_->Run(particle.fields, step, rng);
        const auto it = particle.fields.find(field);
        if (it == particle.fields.end()) {
            stream.why = "not a field of the particle";
            return stream;
        }
        births.push_back(it->second.v);
        if (field == motion_.position) {
            std::array<f64, 3> place{};
            PlaceOf(particle.fields, place);
            for (int k = 0; k < 3; ++k)
                births.back()[k] = place[k];
        }
        stream.width = std::max<u8>(stream.width, it->second.width);
    }
    const u32 depends =
        (init_ ? init_->StoreDepends(field) : 0u) | (evolve_ ? evolve_->StoreDepends(field) : 0u);
    stream.depends = depends;
    const u32 camera = field == scene_.unnudged ? 0u : kCamera;
    const u32 world = scene_.calm ? 0u : kWorld;
    if (const u32 offending = depends & (kUnsupported | world | kPayload | camera);
        offending != 0) {
        stream.why = "reads " + ReadsWhat(offending);
        return stream;
    }
    bool constant = true;
    for (const Lanes& v : births)
        constant = constant && Close(v, births[0], stream.width, options_.tolerance);
    if (constant) {
        stream.form = Form::Constant;
        stream.lo = stream.hi = births[0];
    } else if (AffineInOne(births, stream.width, kFitTolerance, stream.lo, stream.hi)) {
        stream.form = Form::AffineRandom;
    } else {
        stream.why = kRankAboveOne;
    }
    for (std::size_t k = stream.width; k < 4; ++k)
        stream.lo[k] = stream.hi[k] = 0.0;
    return stream;
}

// Birth @p i again, in @p from (its pins with it), through the step at life 0: its position
// and velocity.
bool LayerClassifier::BirthAgain(std::size_t i, const Scene& from, std::array<f64, 3>& position,
                                 std::array<f64, 3>& velocity) {
    Particle particle;
    Birth(model_, layer_, init_ ? &*init_ : nullptr, BirthRng(i), particle, from, handed_, i);
    if (!motion_.beam.axis.empty())
        BeamLaunch(particle.fields, from, options_.seed ^ (kStepSalt + i), particle.life, velocity);
    else if (motion_.pathRead)
        RateAtBirth(particle.fields, from, options_.seed ^ (kStepSalt + i), motion_.position,
                    velocity);
    Rng rng(options_.seed ^ (kStepSalt + i));
    Scene step = from;
    step.dt = 0.0;
    if (evolve_)
        evolve_->Run(particle.fields, step, rng);
    const auto read = [&](const std::string& field, std::array<f64, 3>& value) {
        value = {0.0, 0.0, 0.0};
        const auto it = field.empty() ? particle.fields.end() : particle.fields.find(field);
        if (it == particle.fields.end())
            return false;
        value = {it->second.v[0], it->second.v[1], it->second.v[2]};
        return true;
    };
    const bool placed = PlaceOf(particle.fields, position);
    if (!motion_.pathRead)
        read(motion_.velocity, velocity);
    return placed;
}

void LayerClassifier::ReadBirths() {
    const bool beam = !motion_.beam.axis.empty();
    motion_.birthPosition = BirthOf(motion_.position);
    if (!beam)
        motion_.birthVelocity =
            motion_.pathRead ? BirthOf(motion_.position, true) : BirthOf(motion_.velocity);
    if (!motion_.position.empty()) {
        motion_.seeded = std::min<std::size_t>(options_.seeds, born_.size());
        for (std::size_t i = 0; i < born_.size(); ++i) {
            std::array<f64, 3> position{}, velocity{};
            if (!BirthAgain(i, scene_, position, velocity))
                break;
            motion_.birthPoints.push_back(position);
            motion_.birthVelocities.push_back(velocity);
        }
    }
    // A beam's launches are no field's: read off the births, as its place is.
    if (beam) {
        StreamReading& stream = motion_.birthVelocity;
        stream.width = 3;
        stream.depends = motion_.birthPosition.depends;
        if (motion_.birthPosition.form == Form::Unclassified &&
            motion_.birthPosition.why != kRankAboveOne)
            stream.why = motion_.birthPosition.why;
        else
            ReadAsDraw(stream, motion_.birthVelocities, options_.tolerance);
    }
}

// The shape behind a drawn position: each shape sampler's draw pinned in
// turn to the origin, the axes and one point more, for a few births.
void LayerClassifier::ReadShape() {
    if (!motion_.position.empty() && motion_.birthPosition.form != Form::Constant) {
        using Mat3 = std::array<std::array<f64, 3>, 3>;
        MotionReading::ShapeMap& map = motion_.birthShape;
        constexpr std::array<std::array<f64, 3>, 5> kPins{
            {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0.31, -0.57, 0.77}}};
        const auto near = [](f64 a, f64 b) {
            return std::abs(a - b) <= kProbeTolerance * std::max({1.0, std::abs(a), std::abs(b)});
        };
        for (const corn_read::Sampler& sampler : layer_.samplers) {
            if (sampler.kind != corn_read::SamplerKind::Shape)
                continue;
            bool feeds = false, linear = true, same = true, proportional = true;
            Mat3 a0{};
            std::array<f64, 3> c0{};
            for (std::size_t i = 0; i < std::min<std::size_t>(motion_.seeded, kSomeBirths); ++i) {
                std::array<std::array<f64, 3>, 5> places{};
                for (std::size_t j = 0; j < kPins.size(); ++j) {
                    const std::unordered_map<std::string, std::array<f64, 3>> pins{
                        {sampler.name, kPins[j]}};
                    Scene pinned = scene_;
                    pinned.pins = &pins;
                    std::array<f64, 3> velocity{};
                    BirthAgain(i, pinned, places[j], velocity);
                }
                Mat3 a{};
                for (int k = 0; k < 3; ++k)
                    for (int j = 0; j < 3; ++j) {
                        a[k][j] = places[1 + j][k] - places[0][k];
                        feeds = feeds || std::abs(a[k][j]) > kFeeds;
                    }
                for (int k = 0; k < 3; ++k) {
                    f64 predicted = places[0][k];
                    for (int j = 0; j < 3; ++j)
                        predicted += a[k][j] * kPins[4][j];
                    linear = linear && near(predicted, places[4][k]);
                }
                if (i == 0) {
                    a0 = a;
                    c0 = places[0];
                } else {
                    // The same map, or the same scaled by a draw of its own:
                    // one under 0 mirrors it through its centre.
                    f64 firstNorm = 0.0, norm = 0.0, along = 0.0;
                    for (int k = 0; k < 3; ++k)
                        for (int j = 0; j < 3; ++j) {
                            firstNorm += a0[k][j] * a0[k][j];
                            norm += a[k][j] * a[k][j];
                            along += a0[k][j] * a[k][j];
                        }
                    const f64 ratio =
                        firstNorm > 0.0 ? std::copysign(std::sqrt(norm / firstNorm), along) : 1.0;
                    for (int k = 0; k < 3; ++k) {
                        same = same && near(c0[k], places[0][k]);
                        for (int j = 0; j < 3; ++j) {
                            same = same && near(a0[k][j], a[k][j]);
                            proportional = proportional && near(ratio * a0[k][j], a[k][j]);
                        }
                    }
                }
            }
            if (!feeds)
                continue;
            if (!map.sampler.empty()) {
                map.linear = false;
                map.why = "two shape samplers feed the position";
                break;
            }
            map.sampler = sampler.name;
            map.a = a0;
            map.c = c0;
            // A map scaled per particle by a draw: each birth's scale against
            // the first's, read off the axis the map stretches most.
            bool centred = true;
            if (linear && !same && proportional) {
                int widest = 0;
                f64 most = 0.0;
                for (int j = 0; j < 3; ++j) {
                    const f64 stretch =
                        std::sqrt(a0[0][j] * a0[0][j] + a0[1][j] * a0[1][j] + a0[2][j] * a0[2][j]);
                    if (stretch > most) {
                        most = stretch;
                        widest = j;
                    }
                }
                std::array<f64, 3> axis{};
                axis[static_cast<std::size_t>(widest)] = 1.0;
                for (std::size_t i = 0; i < born_.size() && centred; ++i) {
                    std::array<f64, 3> atOrigin{}, atAxis{}, velocity{};
                    for (const auto& [pin, place] :
                         {std::pair{std::array<f64, 3>{0, 0, 0}, &atOrigin},
                          std::pair{axis, &atAxis}}) {
                        const std::unordered_map<std::string, std::array<f64, 3>> pins{
                            {sampler.name, pin}};
                        Scene pinned = scene_;
                        pinned.pins = &pins;
                        BirthAgain(i, pinned, *place, velocity);
                    }
                    for (int k = 0; k < 3; ++k)
                        centred = centred && near(atOrigin[k], c0[k]);
                    map.scales.push_back(
                        std::sqrt((atAxis[0] - atOrigin[0]) * (atAxis[0] - atOrigin[0]) +
                                  (atAxis[1] - atOrigin[1]) * (atAxis[1] - atOrigin[1]) +
                                  (atAxis[2] - atOrigin[2]) * (atAxis[2] - atOrigin[2])) /
                        most);
                }
                if (!centred)
                    map.scales.clear();
            }
            map.linear = linear && (same || (proportional && centred));
            if (!linear)
                map.why = "the position is not linear in the shape's draw";
            else if (!map.linear)
                map.why = "the position draws more than the shape";
        }
        if (map.sampler.empty() && map.why.empty())
            map.why = "no shape sampler feeds the position";
    }
}

// The births again with the emitter turned about z and moved: does each
// field turn with it, or keep the world's axes?
void LayerClassifier::ReadFrames() {
    if (!motion_.birthPoints.empty()) {
        Scene turned = scene_;
        const f64 cosine = std::cos(kTurn), sine = std::sin(kTurn);
        turned.emitter.r = {{{cosine, -sine, 0.0}, {sine, cosine, 0.0}, {0.0, 0.0, 1.0}}};
        turned.emitter.t = kMove;
        bool pTurns = true, pWorld = true, vTurns = true, vWorld = true;
        const auto close = [](const std::array<f64, 3>& a, const std::array<f64, 3>& b) {
            for (int k = 0; k < 3; ++k)
                if (std::abs(a[k] - b[k]) >
                    kProbeTolerance * std::max({1.0, std::abs(a[k]), std::abs(b[k])}))
                    return false;
            return true;
        };
        for (std::size_t i = 0; i < std::min<std::size_t>(motion_.seeded, kSomeBirths); ++i) {
            std::array<f64, 3> place{}, velocity{};
            BirthAgain(i, turned, place, velocity);
            const std::array<f64, 3>& p0 = motion_.birthPoints[i];
            const std::array<f64, 3>& v0 = motion_.birthVelocities[i];
            const auto turn = [&](const std::array<f64, 3>& x) {
                return std::array<f64, 3>{cosine * x[0] - sine * x[1], sine * x[0] + cosine * x[1],
                                          x[2]};
            };
            std::array<f64, 3> turnedPlace = turn(p0), worldPlace = p0;
            for (int k = 0; k < 3; ++k) {
                turnedPlace[k] += turned.emitter.t[k];
                worldPlace[k] += turned.emitter.t[k];
            }
            pTurns = pTurns && close(place, turnedPlace);
            pWorld = pWorld && close(place, worldPlace);
            vTurns = vTurns && close(velocity, turn(v0));
            vWorld = vWorld && close(velocity, v0);
        }
        const auto frameOf = [](bool turns, bool world) {
            return turns && world ? FrameUse::Either
                   : turns        ? FrameUse::Turns
                   : world        ? FrameUse::World
                                  : FrameUse::Other;
        };
        motion_.positionFrame = frameOf(pTurns, pWorld);
        motion_.velocityFrame = frameOf(vTurns, vWorld);

        // Born at rest, then a quarter second with the emitter turned, tilted
        // and moved: does the particle turn about it, or only move with it?
        if (evolve_ && !motion_.position.empty() &&
            (evolve_->StoreDepends(motion_.position) & kEmitter) != 0) {
            Scene tilted = turned;
            const f64 cosTilt = std::cos(kTilt), sinTilt = std::sin(kTilt);
            tilted.emitter.r = {{{cosine, -sine * cosTilt, sine * sinTilt},
                                 {sine, cosine * cosTilt, -cosine * sinTilt},
                                 {0.0, sinTilt, cosTilt}}};
            bool sTurns = true, sWorld = true;
            for (std::size_t i = 0; i < std::min<std::size_t>(motion_.seeded, kSomeBirths); ++i) {
                Particle particle;
                Birth(model_, layer_, init_ ? &*init_ : nullptr, BirthRng(i), particle, scene_,
                      handed_, i);
                std::array<f64, 3> rest{}, moved{};
                bool read = true;
                for (const auto& [from, placed] :
                     {std::pair{&scene_, &rest}, std::pair{&tilted, &moved}}) {
                    Fields fields = particle.fields;
                    Rng rng(options_.seed ^ (kTurnedSalt + i));
                    Scene step = *from;
                    step.dt = kTurnedStep;
                    step.time = step.effectAge = kTurnedStep;
                    evolve_->Run(fields, step, rng);
                    read = read && PlaceOf(fields, *placed);
                }
                if (!read) {
                    sTurns = sWorld = false;
                    break;
                }
                std::array<f64, 3> turnedPlace = Turned(tilted.emitter.r, rest),
                                   worldPlace = rest;
                for (int k = 0; k < 3; ++k) {
                    turnedPlace[k] += tilted.emitter.t[k];
                    worldPlace[k] += tilted.emitter.t[k];
                }
                sTurns = sTurns && close(moved, turnedPlace);
                sWorld = sWorld && close(moved, worldPlace);
            }
            motion_.stepFrame = frameOf(sTurns, sWorld);
        }
    }
}

// An orbit's births as its spinning frame sees them: each velocity less
// its turn's (F8), read again as a constant, one draw or more.
void LayerClassifier::ReadOrbitBirths() {
    if (!motion_.orbits.empty() && motion_.orbits.size() >= motion_.birthVelocities.size()) {
        std::vector<Lanes> births;
        for (std::size_t i = 0; i < motion_.birthVelocities.size(); ++i) {
            std::array<f64, 3>& velocity = motion_.birthVelocities[i];
            const std::array<f64, 3>& place = motion_.birthPoints[i];
            velocity[0] += motion_.orbits[i] * place[1];
            velocity[1] -= motion_.orbits[i] * place[0];
            births.push_back({velocity[0], velocity[1], velocity[2], 0.0});
        }
        ReadAsDraw(motion_.birthVelocity, births, options_.tolerance);
    }
}

// An axial quad's centre a share of its axis off the point the velocity
// moves (`ReadAnchor`), where the axis changes length over life and nothing
// bends that point's way: the centre goes the same way at a speed of its
// own. With the state still (dt 0), the drawn place at the end of life less
// the one at birth is what the axis carries it by, along v. Each birth's
// velocity becomes its centre's mean over its life, and its axis's rows are
// restated against it.
void LayerClassifier::ReadCarried() {
    // A speed under `kStill`, squared, goes nowhere. What the axis carries
    // the place by lies along v, and is none, within `kCarriedTolerance`; a
    // factor nearer 0 than `kLeastFactor` keeps that much, and so a direction.
    constexpr f64 kStill = 1e-12, kCarriedTolerance = 1e-4, kLeastFactor = 1e-3;
    const bool drawn = motion_.birthVelocity.form != Form::Unclassified ||
                       motion_.birthVelocity.why == kRankAboveOne;
    if (motion_.velocity.empty() || motion_.pathRead || !evolve_ || !drawn ||
        !motion_.anchorAxis.empty() || !motion_.beam.axis.empty() || !motion_.orbits.empty() ||
        motion_.drag > kNoForce || !motion_.drags.empty() || !motion_.accelerations.empty() ||
        std::hypot(motion_.gravity[0], motion_.gravity[1], motion_.gravity[2]) > kNoForce ||
        motion_.birthVelocities.size() != born_.size())
        return;
    // The one axis every billboard draws its quad along, off that point.
    StreamReading* axis = nullptr;
    for (const corn_read::Renderer& renderer : layer_.renderers) {
        if (!renderer.enabled)
            continue;
        std::string position;
        for (const corn_read::RendererInput& input : renderer.inputs)
            if (position.empty() && input.semantic == corn_read::kInputPosition &&
                input.additional.empty())
                position = input.field;
        StreamReading* own = nullptr;
        for (StreamReading& stream : reading_.streams)
            if (stream.field == AxisField(renderer, 0) && stream.ahead != 0.0 &&
                !stream.alongRows.empty())
                own = &stream;
        if (own == nullptr || position != motion_.position || (axis != nullptr && axis != own))
            return;
        axis = own;
    }
    const std::size_t seeded = std::min<std::size_t>(options_.seeds, born_.size());
    if (axis == nullptr || axis->alongRows.size() != seeded * lifeGrid_.size())
        return;
    std::vector<f64> factors;
    bool carries = false;
    for (std::size_t i = 0; i < born_.size(); ++i) {
        const std::array<f64, 3>& velocity = motion_.birthVelocities[i];
        const f64 life = born_[i].life;
        const f64 speedSquared =
            velocity[0] * velocity[0] + velocity[1] * velocity[1] + velocity[2] * velocity[2];
        if (!std::isfinite(life) || !(life > 0.0) || !(speedSquared > kStill))
            return;
        std::array<std::array<f64, 3>, 2> places{};
        for (std::size_t end = 0; end < 2; ++end) {
            Fields fields = born_[i].fields;
            fields["self.lifeRatio"] = Scalar(static_cast<f64>(end));
            Rng rng(options_.seed ^ (kStepSalt + i));
            Scene step = scene_;
            step.dt = 0.0;
            step.time = step.effectAge = static_cast<f64>(end) * life;
            evolve_->Run(fields, step, rng);
            if (!PlaceOf(fields, places[end]))
                return;
        }
        f64 along = 0.0, moved = 0.0, off = 0.0;
        for (int k = 0; k < 3; ++k) {
            along += (places[1][k] - places[0][k]) * velocity[k] / speedSquared;
            moved += (places[1][k] - places[0][k]) * (places[1][k] - places[0][k]);
        }
        for (int k = 0; k < 3; ++k)
            off += std::pow(places[1][k] - places[0][k] - along * velocity[k], 2.0);
        if (std::sqrt(off) > kCarriedTolerance * std::sqrt(moved))
            return;
        factors.push_back(1.0 + along / life);
        carries = carries || std::abs(along / life) > kCarriedTolerance;
    }
    if (!carries)
        return;
    MotionReading::Carried& carried = motion_.carried;
    carried.on = true;
    carried.least = kHuge;
    carried.most = -kHuge;
    std::vector<Lanes> births;
    for (std::size_t i = 0; i < born_.size(); ++i) {
        const f64 factor = std::abs(factors[i]) >= kLeastFactor
                               ? factors[i]
                               : std::copysign(kLeastFactor, factors[i]);
        carried.least = std::min(carried.least, factor);
        carried.most = std::max(carried.most, factor);
        std::array<f64, 3>& velocity = motion_.birthVelocities[i];
        for (f64& lane : velocity)
            lane *= factor;
        births.push_back({velocity[0], velocity[1], velocity[2], 0.0});
        for (std::size_t k = 0; i < seeded && k < lifeGrid_.size(); ++k) {
            std::array<f64, 3>& row = axis->alongRows[i * lifeGrid_.size() + k];
            row[1] /= factor;
            row[2] *= std::abs(factor);
        }
    }
    ReadAsDraw(motion_.birthVelocity, births, options_.tolerance);
}

void LayerClassifier::NotePositionReads() {
    motion_.spatial =
        !motion_.position.empty() && (((init_ ? init_->StoreDepends(motion_.position) : 0u) |
                                       (evolve_ ? evolve_->StoreDepends(motion_.position) : 0u)) &
                                      kSpatial) != 0;
    motion_.followsEmitter = evolve_ && !motion_.position.empty() &&
                             (evolve_->StoreDepends(motion_.position) & kEmitter) != 0;
}

} // namespace whiteout::flakes::corn_dag

// A quad off the camera's axes as a StarCraft II instance type (D§10.4).

#include "orient.h"

#include "stream_use.h"

#include <cstdio>
#include <cstdlib>

namespace whiteout::flakes::corn_fit {

void MirrorAxial(u32 mode, cross::Sc2ParticleSpec& spec, f64 along,
                 const std::function<void(std::string)>& ledger) {
    const m3::ParticleEmitter& record = spec.record;
    const Vector2f tiling = AxialTiling(mode, record.instanceType, along);
    if (mode == corn_read::kBillboardAxisCapsule || (tiling.x == 1.0f && tiling.y == 1.0f))
        return;
    if (record.flipbookColumns > 1 || record.flipbookRows > 1) {
        ledger("billboard: its atlas reads the texture the other way: not mirrored, which "
               "would take a mirrored copy of the atlas");
        return;
    }
    spec.look.uvTiling = tiling;
}

namespace {

/// The axis every particle of a stream shares, and the lengths they draw it
/// at over that one (1 and 1: all alike).
struct SharedAxis {
    std::array<f64, 3> axis{};
    f64 shortest = 1.0, longest = 1.0;
};

/// @p stream as one axis: a constant, or a draw between two ends that lie one
/// way from the origin, each particle its own length along it; then the
/// sampled births' mean. None where the particles' axes differ in direction,
/// or where a tail's length is such a draw's exactly.
std::optional<SharedAxis> AxisShared(const corn_dag::StreamReading& stream) {
    // Two ends lie one way where each is longer than `kNoAxis` and they are
    // within this of parallel, of their lengths' product.
    constexpr f64 kNoAxis = 1e-9;
    constexpr f64 kOneWay = 1e-6;
    const std::array<f64, 3> lo{stream.lo[0], stream.lo[1], stream.lo[2]};
    const std::array<f64, 3> hi{stream.hi[0], stream.hi[1], stream.hi[2]};
    if (stream.form == Form::Constant)
        return SharedAxis{lo};
    // A tail draws one that follows its velocity, each at its own length.
    if (stream.form != Form::AffineRandom || stream.alongScale != 0.0 ||
        stream.alongLength != 0.0 || !stream.alongBy.empty())
        return std::nullopt;
    const f64 lengthLo = std::sqrt(lo[0] * lo[0] + lo[1] * lo[1] + lo[2] * lo[2]);
    const f64 lengthHi = std::sqrt(hi[0] * hi[0] + hi[1] * hi[1] + hi[2] * hi[2]);
    const f64 along = lo[0] * hi[0] + lo[1] * hi[1] + lo[2] * hi[2];
    if (!(lengthLo > kNoAxis) || !(lengthHi > kNoAxis) ||
        along < (1.0 - kOneWay) * lengthLo * lengthHi)
        return std::nullopt;
    f64 mean = 0.5;
    if (!stream.draws.empty()) {
        mean = 0.0;
        for (const f64 draw : stream.draws)
            mean += draw / static_cast<f64>(stream.draws.size());
    }
    SharedAxis out;
    for (std::size_t k = 0; k < 3; ++k)
        out.axis[k] = lo[k] + (hi[k] - lo[k]) * mean;
    const f64 length = lengthLo + (lengthHi - lengthLo) * mean;
    out.shortest = std::min(lengthLo, lengthHi) / length;
    out.longest = std::max(lengthLo, lengthHi) / length;
    return out;
}

/// An axis @p length long at its mean where each particle draws its own:
/// said. A beam shows its length before its width, and a SingleAxis quad's
/// length is so many of its sizes: where the axis is over `kLengthFirst` of the
/// record's mean size @p key, the size is held at that mean and takes the
/// length's draw, so each beam keeps a length of the source's for its whole
/// life. True where it is held so.
bool DrawLength(const SharedAxis& shared, f64 length, f64 key, m3::ParticleEmitter& record,
                const std::function<void(std::string)>& ledger) {
    // Lengths drawn nearer than this, of their mean, are one.
    constexpr f64 kLengthSaid = 0.01;
    if (shared.longest - shared.shortest <= kLengthSaid)
        return false;
    const bool beam = length > kLengthFirst * key;
    char line[320];
    std::snprintf(line, sizeof line,
                  "billboard: its axis lies one way at a length each particle draws, %.2f to "
                  "%.2f of their mean: %s",
                  shared.shortest, shared.longest,
                  beam ? "a beam, its length kept: its size is held at its mean and takes the "
                         "length's draw, its width's own curve and draw lost"
                       : "drawn at the mean");
    ledger(line);
    if (!beam)
        return false;
    // Uniform between the ends, about the mean size.
    const f64 middle = 0.5 * (shared.shortest + shared.longest);
    const f32 least = static_cast<f32>(key * shared.shortest / middle);
    const f32 most = static_cast<f32>(key * shared.longest / middle);
    record.sizeAnimation.initValue = {least, least, least};
    record.sizeRandomAnimation.initValue = {most, most, most};
    record.sizeRandomEnable = 1;
    return true;
}

} // namespace

void Orient(const corn_read::Renderer& r, const corn_dag::LayerReading& reading,
            cross::Sc2ParticleSpec& spec, const std::function<void(std::string)>& ledger,
            const std::array<std::array<f64, 3>, 3>& frame, bool& framed) {
    static constexpr const char* kModes[] = {"screen",   "view position", "axis",
                                             "spheroid", "capsule",       "plane"};
    m3::ParticleEmitter& record = spec.record;
    const u32 mode = std::min<u32>(r.billboardMode, corn_read::kBillboardPlaneAligned);
    const corn_dag::StreamReading* axis = AxisStream(r, reading, 0);
    const corn_dag::StreamReading* normal = AxisStream(r, reading, 1);
    // A vector shorter than this has no direction (`unit`).
    constexpr f64 kNoLength = 1e-12;
    // A facing is leant this far off z before z is crossed with it.
    constexpr f64 kHairOffZ = 1e-6;
    // A plane's |Axis1| further than this from 1 is said to be drawn square.
    constexpr f64 kSquareTolerance = 0.01;
    // A constant stream's value in the world: one read at rest is in the
    // effect's frame, which the game spawns turned (F2).
    const auto turned = [&](const std::array<f64, 3>& v, bool atRest) {
        if (!atRest)
            return v;
        framed = true;
        std::array<f64, 3> out{};
        for (std::size_t j = 0; j < 3; ++j)
            out[j] = v[0] * frame[0][j] + v[1] * frame[1][j] + v[2] * frame[2][j];
        return out;
    };
    const auto world = [&](const corn_dag::StreamReading& stream) {
        return turned({stream.lo[0], stream.lo[1], stream.lo[2]}, stream.atRest);
    };
    if ((axis != nullptr && axis->atRest && axis->form == Form::Constant) ||
        (normal != nullptr && normal->atRest && normal->form == Form::Constant))
        ledger("billboard: its axes turn with the node: read at rest, right while the node does "
               "not turn");
    if (mode == corn_read::kBillboardPlaneAligned && axis != nullptr && normal != nullptr &&
        axis->form == Form::Constant && normal->form == Form::Constant) {
        using V = std::array<f64, 3>;
        const auto cross = [](const V& a, const V& b) {
            return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                     a[0] * b[1] - a[1] * b[0]};
        };
        const auto dot = [](const V& a, const V& b) {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        };
        const auto unit = [&](const V& a) {
            const f64 l = std::sqrt(dot(a, a));
            return l > kNoLength ? V{a[0] / l, a[1] / l, a[2] / l} : V{0.0, 0.0, 0.0};
        };
        // Fixed in the source's world, and read in the same axes by the
        // record's facing (G4: a wall turned a quarter lies across the
        // source's from above).
        const V a0 = world(*axis);
        const V a1 = world(*normal);
        const V facing = unit(a1);
        // Axis1 is near z where its z is over this share of its length.
        constexpr f64 kNearZ = 0.9;
        // The source's width (`CPlanarBillboarderQuad::Align`; with Axis0 on
        // Axis1, across Axis1 from x when Axis1 is near z, else from z), and
        // StarCraft II's for that facing (ExpandQuad: z × the facing, a hair
        // off z).
        V width = unit(cross(a0, a1));
        if (dot(width, width) < 0.5) {
            const bool fromX = std::abs(a1[2]) > kNearZ * std::sqrt(dot(a1, a1));
            width = unit(cross(a1, fromX ? V{1.0, 0.0, 0.0} : V{0.0, 0.0, 1.0}));
        }
        const V right =
            unit(cross(V{0.0, 0.0, 1.0}, unit(V{facing[0], facing[1] + kHairOffZ, facing[2]})));
        if (dot(facing, facing) > 0.5 && dot(width, width) > 0.5) {
            // MakeRotation turns clockwise about the facing, and the source
            // turns its plane's quad by minus its angle: the record's angle is
            // the source's less the turn from StarCraft II's width to its own.
            const f32 turn =
                static_cast<f32>(std::atan2(dot(facing, cross(right, width)), dot(right, width)));
            record.instanceType = m3::ParticleInstanceType::FaceWorldDir;
            record.instanceAngle = {static_cast<f32>(facing[0]), static_cast<f32>(facing[1]),
                                    static_cast<f32>(facing[2])};
            record.rotationAnimation.initValue.x -= turn;
            record.rotationRandomAnimation.initValue.x -= turn;
            spec.look.twoSided = true;
            if (std::abs(std::sqrt(dot(a1, a1)) - 1.0) > kSquareTolerance)
                ledger("billboard: a plane's height is |Axis1| times its width: drawn square");
            return;
        }
    }
    // A plane facing its velocity: FaceTravelDir, whose width is z × v̂. The
    // source's is Axis0 × v̂, so the turn between them is one angle only for
    // some axes (upright: none); each sampled birth's must agree. The kernel
    // reads the raw velocity, so in world space alone.
    if (mode == corn_read::kBillboardPlaneAligned && axis != nullptr && normal != nullptr &&
        axis->form == Form::Constant && normal->alongLength != 0.0 && normal->alongBy.empty() &&
        (record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) ==
            m3::ParticleAdditionalFlag::WorldSpace) {
        using V = std::array<f64, 3>;
        const auto cross = [](const V& a, const V& b) {
            return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                     a[0] * b[1] - a[1] * b[0]};
        };
        const auto dot = [](const V& a, const V& b) {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        };
        const auto unit = [&](const V& a) {
            const f64 l = std::sqrt(dot(a, a));
            return l > kNoLength ? V{a[0] / l, a[1] / l, a[2] / l} : V{0.0, 0.0, 0.0};
        };
        const V a0{axis->lo[0], axis->lo[1], axis->lo[2]};
        const corn_dag::MotionReading& motion = reading.motion;
        // The births' turns agree within this, radians.
        constexpr f64 kTurnTolerance = 1e-2;
        bool one = normal->alongLength > 0.0, seen = false;
        f64 turn = 0.0;
        for (std::size_t i = 0; i < motion.seeded && i < motion.birthVelocities.size() && one;
             ++i) {
            const V v = unit(motion.birthVelocities[i]);
            const V width = unit(cross(a0, v));
            if (dot(v, v) < 0.5 || dot(width, width) < 0.5)
                continue;
            const V right = unit(cross(V{0.0, 0.0, 1.0}, unit(V{v[0], v[1] + kHairOffZ, v[2]})));
            const f64 birthTurn = std::atan2(dot(v, cross(right, width)), dot(right, width));
            if (!seen)
                turn = birthTurn;
            seen = true;
            one =
                std::abs(std::remainder(birthTurn - turn, 2.0 * std::numbers::pi)) < kTurnTolerance;
        }
        if (seen && one) {
            record.instanceType = m3::ParticleInstanceType::FaceTravelDir;
            record.rotationAnimation.initValue.x -= static_cast<f32>(turn);
            record.rotationRandomAnimation.initValue.x -= static_cast<f32>(turn);
            spec.look.twoSided = true;
            if (std::abs(std::abs(normal->alongLength) - 1.0) > kSquareTolerance)
                ledger("billboard: a plane's height is |Axis1| times its width: drawn square");
            return;
        }
    }
    const f64 key = MeanSizeKey(record);
    const bool sized = record.sizeRandomEnable ||
                       record.sizeAnimation.initValue.x != record.sizeAnimation.initValue.z ||
                       record.sizeAnimation.initValue.x != record.sizeAnimation.initValue.y;
    const bool axial = mode >= corn_read::kBillboardAxisQuad &&
                       mode <= corn_read::kBillboardAxisCapsule && axis != nullptr && key > 0.0;
    const f64 caps = mode == corn_read::kBillboardAxisQuad ? 0.0 : key;
    const auto mirror = [&](f64 along) { MirrorAxial(mode, spec, along, ledger); };
    // Along the velocity: centred on the particle (Tail), or behind it where
    // the motion is read at the point the quad trails (Trail, which draws
    // from its particle back along v). What stands off it is a loss.
    // @p along: Axis0 with the velocity (> 0) or against it.
    const auto tail = [&](f64 along) {
        // A quad this share of its length behind its particle trails it; one
        // further than `kStandsOff` of its length off is a loss.
        constexpr f64 kTrailsBehind = 0.25;
        constexpr f64 kStandsOff = 0.02;
        const bool anchored = !reading.motion.anchorAxis.empty();
        const bool trails = anchored && axis->ahead < -kTrailsBehind;
        record.instanceType =
            trails ? m3::ParticleInstanceType::Trail : m3::ParticleInstanceType::Tail;
        mirror(along);
        const f64 off = trails ? axis->ahead + 0.5 : axis->ahead;
        if (std::abs(off) <= kStandsOff || (!anchored && axis->alongLength != 0.0))
            return;
        const corn_dag::MotionReading::Carried& carried = reading.motion.carried;
        char line[256];
        if (carried.on && !anchored)
            std::snprintf(line, sizeof(line),
                          "billboard: a quad off the point the velocity moves by %.2f of a length "
                          "that changes: its centre's own way, the mean over its life, %.2f to "
                          "%.2f of that point's speed",
                          off, carried.least, carried.most);
        else
            std::snprintf(line, sizeof(line),
                          anchored ? "billboard: a Trail off the source's quad: %.2f of its length "
                                     "along its axis"
                                   : "billboard: a quad off the point the velocity moves: %.2f of "
                                     "its length along its axis, its offset at birth kept",
                          off);
        ledger(line);
    };
    // A fixed axis in the world (a constant reads no emitter): SingleAxis,
    // whose half height is |instanceAngle| half sizes. It spins its quad by
    // the angle, the source's axial quads never do. One way for every
    // particle at a length each draws: at their mean length.
    if (const std::optional<SharedAxis> shared = axial ? AxisShared(*axis) : std::nullopt) {
        // An axis no longer than this is none.
        constexpr f64 kNoAxis = 1e-9;
        const std::array<f64, 3> worldAxis = turned(shared->axis, axis->atRest);
        const f64 length = std::sqrt(worldAxis[0] * worldAxis[0] + worldAxis[1] * worldAxis[1] +
                                     worldAxis[2] * worldAxis[2]);
        if (length > kNoAxis) {
            const bool held = DrawLength(*shared, length, key, record, ledger);
            const f64 scale = (length + caps) / (key * length);
            record.instanceType = m3::ParticleInstanceType::SingleAxis;
            record.instanceAngle = {static_cast<f32>(worldAxis[0] * scale),
                                    static_cast<f32>(worldAxis[1] * scale),
                                    static_cast<f32>(worldAxis[2] * scale)};
            record.rotationAnimation.initValue = {0.0f, 0.0f, 0.0f};
            record.rotationRandomAnimation.initValue = {0.0f, 0.0f, 0.0f};
            record.rotationRandomEnable = 0;
            mirror(1.0);
            ledger("billboard: an axis quad widens across the camera's direction, the source's "
                   "across each particle's view (apart looking down the axis)");
            if (sized && !held)
                ledger("billboard: an axis's length scales with its size, the source's does not");
            return;
        }
    }
    // Along the velocity at a length of the size (·|v|): exact, the size
    // being half the key.
    if (axial && !axis->alongBy.empty() && axis->alongBy == SizeField(r)) {
        tail(axis->alongScale);
        const f64 length = 0.5 * std::abs(axis->alongScale);
        if (!axis->alongBySpeed) {
            record.flags |= m3::ParticleFlag::FixTailLengthOnCreation;
            record.tailLength = static_cast<f32>(length + caps / key);
            return;
        }
        record.tailLength = static_cast<f32>(length);
        if (caps > 0.0)
            ledger(std::string("billboard: a ") + kModes[mode] +
                   "'s caps: its tail scales them with the speed");
        return;
    }
    if (axial && (axis->alongScale != 0.0 || axis->alongLength != 0.0) && axis->alongBy.empty()) {
        tail(axis->alongScale != 0.0 ? axis->alongScale : axis->alongLength);
        if (axis->alongLength != 0.0) {
            record.flags |= m3::ParticleFlag::FixTailLengthOnCreation;
            record.tailLength = static_cast<f32>((std::abs(axis->alongLength) + caps) / key);
            if (sized)
                ledger("billboard: a tail's length scales with its size, the source's does not");
            return;
        }
        const corn_dag::MotionReading& motion = reading.motion;
        std::vector<f64> speeds;
        for (std::size_t i = 0; i < motion.seeded && i < motion.birthVelocities.size(); ++i) {
            const auto& v = motion.birthVelocities[i];
            speeds.push_back(std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
        }
        std::sort(speeds.begin(), speeds.end());
        const f64 median = speeds.empty() ? 1.0 : speeds[speeds.size() / 2];
        const f64 k = std::abs(axis->alongScale);
        // The share of the births under speed 1 the ledger says so from.
        constexpr f64 kSlowShare = 0.05;
        // Below speed 1 StarCraft II holds the length it has at 1.
        record.tailLength = static_cast<f32>((k * median + caps) / (key * std::max(1.0, median)));
        const f64 slow =
            speeds.empty() ? 0.0
                           : static_cast<f64>(std::lower_bound(speeds.begin(), speeds.end(), 1.0) -
                                              speeds.begin()) /
                                 static_cast<f64>(speeds.size());
        if (caps > 0.0)
            ledger(std::string("billboard: a ") + kModes[mode] +
                   "'s caps, its length matched at the median speed");
        if (slow > kSlowShare)
            ledger("billboard: a tail holds its length below speed 1 (" + std::to_string(slow) +
                   " of the births)");
        if (sized)
            ledger("billboard: a tail's length scales with its size, the source's does not");
        return;
    }
    // Along the velocity at a length of its own (a curve of life times a
    // draw): the one tail nearest the source's length over the sampled rows,
    // least squares against `key(t)·T·max(1, |v|)`, its residual reported.
    if (axial && !axis->alongRows.empty())
        if (const std::optional<OwnLength> own = FitOwnLength(*axis, mode, record)) {
            tail(own->along);
            ledger(own->said);
            return;
        }
    std::string what = std::string("billboard: ") + kModes[mode];
    for (u32 which = 0; which < 2; ++which) {
        const corn_dag::StreamReading* stream = AxisStream(r, reading, which);
        what += std::string(which == 0 ? ", Axis0 " : ", Axis1 ") +
                (stream == nullptr          ? "none"
                 : !stream->alongBy.empty() ? (stream->alongBySpeed ? "k·field·v" : "k·field·v/|v|")
                 : stream->alongScale != 0.0  ? "k·v"
                 : stream->alongLength != 0.0 ? "L·v/|v|"
                 : stream->form == Form::Unclassified
                     ? "(" + stream->why.substr(0, stream->why.find(':')) + ")"
                     : std::string(corn_dag::FormName(stream->form)));
    }
    ledger(what + ": drawn facing the camera");
}

} // namespace whiteout::flakes::corn_fit

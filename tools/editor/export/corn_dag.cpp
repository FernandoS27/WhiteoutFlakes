#include "corn_dag.h"

#include <cornflakes/sampler/turbulence.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>

namespace whiteout::flakes::corn_dag {

namespace {

using corn_read::DagNode;
using corn_read::NodeOp;

constexpr f64 kTwoPi = 2.0 * std::numbers::pi;

// xform masks, as `cbem_dispatchers.cpp` reads them.
constexpr u32 kFilter = 0x07u;
constexpr u32 kFilterT = 0x01u;
constexpr u32 kFilterQ = 0x02u;
constexpr u32 kFilterS = 0x04u;
constexpr u32 kSpaceMask = 0x3u;
constexpr u32 kSpaceLocalBit = 0x02u;
constexpr u32 kSpaceEnterShift = 3u;
constexpr u32 kSpaceLeaveShift = 5u;

f64 Lane(const Value& v, std::size_t i) {
    return v.width <= 1 ? v.v[0] : (i < v.width ? v.v[i] : 0.0);
}

Value Scalar(f64 x, bool integral = false) {
    Value v;
    v.v[0] = x;
    v.width = 1;
    v.integral = integral;
    return v;
}

Value Vec(std::initializer_list<f64> lanes) {
    Value v;
    std::size_t i = 0;
    for (const f64 x : lanes)
        if (i < 4)
            v.v[i++] = x;
    v.width = static_cast<u8>(i);
    return v;
}

i32 AsI32(f64 x) {
    if (!std::isfinite(x))
        return 0;
    if (x >= 2147483647.0)
        return 2147483647;
    if (x <= -2147483648.0)
        return std::numeric_limits<i32>::min();
    return static_cast<i32>(x);
}

/// An int lane holding a float's bits (a generator's carry, trap 8).
f64 FloatBitsOf(f64 lane) {
    return static_cast<f64>(std::bit_cast<f32>(AsI32(lane)));
}

f64 BitsOfFloat(f64 x) {
    return static_cast<f64>(std::bit_cast<i32>(static_cast<f32>(x)));
}

std::array<f64, 3> Xyz(const Value& v) {
    return {Lane(v, 0), Lane(v, 1), Lane(v, 2)};
}

/// The call's receiver kind, as the layer's samplers name it.
corn_read::SamplerKind ReceiverKind(const corn_read::Layer& layer, const std::string& object) {
    const corn_read::Sampler* s = layer.FindSampler(object);
    return s != nullptr ? s->kind : corn_read::SamplerKind::Unknown;
}

// --- Shapes, sampled as PopcornFX's samplers distribute them --------------

std::array<f64, 3> RotateEuler(const std::array<f64, 3>& p, const std::array<f32, 3>& e) {
    // Applied x, then y, then z, in radians.
    std::array<f64, 3> v = p;
    const f64 cx = std::cos(e[0]), sx = std::sin(e[0]);
    v = {v[0], cx * v[1] - sx * v[2], sx * v[1] + cx * v[2]};
    const f64 cy = std::cos(e[1]), sy = std::sin(e[1]);
    v = {cy * v[0] + sy * v[2], v[1], -sy * v[0] + cy * v[2]};
    const f64 cz = std::cos(e[2]), sz = std::sin(e[2]);
    v = {cz * v[0] - sz * v[1], sz * v[0] + cz * v[1], v[2]};
    return v;
}

/// A point of @p shape in its own frame (axis z), and false for a shape this
/// evaluator does not sample (a mesh).
bool SampleShape(const corn_read::Shape& s, Rng& rng, std::array<f64, 3>& out) {
    const bool volume = s.dimensionality == corn_read::Dimensionality::Volume;
    const f64 r1 = s.radius;
    const f64 r0 = s.innerRadius;
    const auto radial = [&](f64 dims) {
        // Volume: uniform in the shell between the radii (a cylinder's with an
        // inner one as cornflakes draws it); surface: on the outer shell, or
        // on either shell when an inner one is set (trap 6), weighted by area.
        if (volume && dims == 2.0 && r0 > 0.0 && r1 > 0.0) {
            const f64 e = 0.5 * (r0 / r1 + 1.0);
            return std::pow(rng.Uniform(), e) * (r1 - r0) + r0;
        }
        if (volume) {
            const f64 a = std::pow(std::min(r0, r1), dims);
            const f64 b = std::pow(std::max(r0, r1), dims);
            return std::pow(a + (b - a) * rng.Uniform(), 1.0 / dims);
        }
        if (r0 > 0.0) {
            const f64 w0 = std::pow(r0, dims - 1.0);
            const f64 w1 = std::pow(r1, dims - 1.0);
            return rng.Uniform() * (w0 + w1) < w1 ? r1 : r0;
        }
        return r1;
    };
    switch (s.type) {
    case corn_read::ShapeType::Sphere:
    case corn_read::ShapeType::ComplexEllipsoid: {
        const f64 z = 2.0 * rng.Uniform() - 1.0;
        const f64 phi = kTwoPi * rng.Uniform();
        const f64 sz = std::sqrt(std::max(0.0, 1.0 - z * z));
        const f64 r = radial(3.0);
        // Only the ellipsoid reads the hemisphere flag (`cbem_dispatchers.cpp`).
        const bool half = s.hemisphere && s.type == corn_read::ShapeType::ComplexEllipsoid;
        out = {sz * std::cos(phi) * r, sz * std::sin(phi) * r, (half ? std::abs(z) : z) * r};
        return true;
    }
    case corn_read::ShapeType::Cylinder: {
        const f64 phi = kTwoPi * rng.Uniform();
        const f64 r = radial(2.0);
        const f64 h = s.height * (rng.Uniform() - 0.5);
        out = {std::cos(phi) * r, std::sin(phi) * r, h};
        return true;
    }
    case corn_read::ShapeType::Box: {
        // The dimensions are the box's full size.
        out = {(2.0 * rng.Uniform() - 1.0) * 0.5 * s.box[0],
               (2.0 * rng.Uniform() - 1.0) * 0.5 * s.box[1],
               (2.0 * rng.Uniform() - 1.0) * 0.5 * s.box[2]};
        const std::array<f64, 3> area{s.box[1] * s.box[2], s.box[2] * s.box[0],
                                      s.box[0] * s.box[1]};
        const f64 total = area[0] + area[1] + area[2];
        if (!volume && total > 0.0) {
            // Push one coordinate to a face, its pair picked by area.
            const f64 u = rng.Uniform() * total;
            const std::size_t axis = u < area[0] ? 0 : u < area[0] + area[1] ? 1 : 2;
            out[axis] = (rng.Uniform() < 0.5 ? -0.5 : 0.5) * s.box[axis];
        }
        return true;
    }
    case corn_read::ShapeType::Capsule:
    case corn_read::ShapeType::Cone: {
        const f64 phi = kTwoPi * rng.Uniform();
        const f64 t = rng.Uniform();
        const f64 r = (s.type == corn_read::ShapeType::Cone ? (1.0 - t) : 1.0) * radial(2.0);
        out = {std::cos(phi) * r, std::sin(phi) * r, s.height * t};
        return true;
    }
    default:
        out = {0, 0, 0};
        return false;
    }
}

std::array<f64, 3> ApplyFrame(const Frame& f, const std::array<f64, 3>& in, u32 filter, bool point,
                              bool inverse) {
    const bool wantT = point && (filter & kFilterT) != 0;
    const bool wantQ = (filter & kFilterQ) != 0;
    const bool wantS = (filter & kFilterS) != 0;
    std::array<f64, 3> v = in;
    std::array<f64, 3> out = in;
    if (inverse) {
        if (wantT)
            for (int i = 0; i < 3; ++i)
                v[i] -= f.t[i];
        if (wantQ)
            for (int i = 0; i < 3; ++i)
                out[i] = f.r[0][i] * v[0] + f.r[1][i] * v[1] + f.r[2][i] * v[2];
        else
            out = v;
        if (wantS)
            for (int i = 0; i < 3; ++i)
                out[i] = f.s[i] > 0.0 ? out[i] / f.s[i] : out[i];
        return out;
    }
    if (wantS)
        for (int i = 0; i < 3; ++i)
            v[i] *= f.s[i];
    if (wantQ)
        for (int i = 0; i < 3; ++i)
            out[i] = f.r[i][0] * v[0] + f.r[i][1] * v[1] + f.r[i][2] * v[2];
    else
        out = v;
    if (wantT)
        for (int i = 0; i < 3; ++i)
            out[i] += f.t[i];
    return out;
}

} // namespace

u64 Rng::Bits() {
    u64 z = (state_ += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

f64 Rng::Uniform() {
    if (corner_)
        return ((mask_ >> (calls_++ & 63u)) & 1u) != 0
                   ? static_cast<f64>(std::nextafter(1.0f, 0.0f))
                   : 0.0;
    return static_cast<f64>(Bits() >> 11) * (1.0 / 9007199254740992.0);
}

Evaluator::Evaluator(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                     const corn_read::Program& program)
    : model_(model), layer_(layer), program_(program) {
    values_.resize(program.nodes.size());
    evaluated_.resize(program.nodes.size(), 0);
    depends_.resize(program.nodes.size(), 0);
    for (std::size_t i = 0; i < program.nodes.size(); ++i)
        index_[program.nodes[i].id] = i;
    // Dependencies, in node order: a node's arguments come before it.
    for (std::size_t i = 0; i < program.nodes.size(); ++i) {
        const DagNode& n = program.nodes[i];
        u32 d = 0;
        for (const i32 a : n.args)
            if (const auto it = index_.find(a); it != index_.end() && it->second < i)
                d |= depends_[it->second];
        switch (n.op) {
        case NodeOp::External:
            if (n.name == "self.lifeRatio" || n.name == "self.invLife")
                d |= kLife;
            else if (n.name == "scene.dt")
                d |= kDt;
            else if (n.name == "scene.time")
                d |= kClock;
            else if (n.name.rfind("__a_", 0) == 0)
                d |= kAttribute;
            else
                d |= kField;
            break;
        case NodeOp::Call: {
            const std::string& c = n.name;
            const corn_read::SamplerKind kind = ReceiverKind(layer, n.object);
            if (c == "rand" || c == "vrand" || c == "samplePosition" || c == "sampleNormal" ||
                c == "sampleTangent" || c == "samplePCoords")
                d |= kBirthRandom;
            else if (c == "effect.age")
                d |= kClock;
            else if (c == "effect.isRunning")
                d |= kRunning;
            else if (c.rfind("view.", 0) == 0)
                d |= kCamera;
            else if (c.rfind("xform_", 0) == 0 || c == "effect.position" ||
                     c.rfind("effect.axis", 0) == 0)
                d |= kEmitter;
            else if (c == "closestF3" || c.rfind("sumKernel", 0) == 0)
                d |= kSpatial;
            else if (c.rfind("scene.intersect", 0) == 0 ||
                     kind == corn_read::SamplerKind::Turbulence)
                d |= kWorld;
            else if (c.rfind("extractPayloadElement", 0) == 0)
                d |= kPayload;
            break;
        }
        default:
            break;
        }
        depends_[i] = d;
    }
}

void Evaluator::Note(const std::string& what) {
    if (std::find(unsupported_.begin(), unsupported_.end(), what) == unsupported_.end())
        unsupported_.push_back(what);
    if (current_ < depends_.size())
        depends_[current_] |= kUnsupported;
}

const Value& Evaluator::ValueOf(i32 node) const {
    static const Value kZero{};
    const auto it = index_.find(node);
    return it == index_.end() ? kZero : values_[it->second];
}

u32 Evaluator::DependsOn(i32 node) const {
    const auto it = index_.find(node);
    return it == index_.end() ? 0u : depends_[it->second];
}

u32 Evaluator::StoreDepends(std::string_view field) const {
    const i32 n = program_.StoreOf(field);
    if (n >= 0)
        return DependsOn(n);
    // A spatial layer it files in (handle, place, payload id): the place.
    if (std::none_of(program_.externals.begin(), program_.externals.end(),
                     [&](const corn_read::External& e) { return e.is == "spatial" && e.name == field; }))
        return 0u;
    u32 d = 0;
    for (const DagNode& c : program_.nodes)
        if (c.op == NodeOp::Call && c.name == "appendPayload" && c.object == field && c.args.size() >= 2)
            d |= DependsOn(c.args[1]);
    return d;
}

u32 Evaluator::GenerateDepends() const {
    u32 d = 0;
    for (std::size_t i = 0; i < program_.nodes.size(); ++i)
        if (program_.nodes[i].op == NodeOp::Call && program_.nodes[i].name == "generate")
            d |= depends_[i];
    return d;
}

std::vector<std::string> Evaluator::StoreReads(std::string_view field) const {
    std::vector<std::string> out;
    const i32 root = program_.StoreOf(field);
    if (root < 0)
        return out;
    std::vector<i32> stack{root};
    std::vector<u8> seen(program_.nodes.size(), 0);
    while (!stack.empty()) {
        const auto it = index_.find(stack.back());
        stack.pop_back();
        if (it == index_.end() || seen[it->second])
            continue;
        seen[it->second] = 1;
        const DagNode& n = program_.nodes[it->second];
        if (n.op == NodeOp::External && n.name.rfind("__a_", 0) != 0 &&
            n.name.rfind("scene.", 0) != 0 &&
            std::find(out.begin(), out.end(), n.name) == out.end())
            out.push_back(n.name);
        for (const i32 a : n.args)
            stack.push_back(a);
    }
    return out;
}

bool Evaluator::Run(Fields& fields, const Scene& scene, Rng& rng) {
    if (scene.unnudged.empty() || (StoreDepends(scene.unnudged) & kCamera) == 0)
        return RunOnce(fields, scene, rng);
    // A push toward a far camera is along its axis: the six cancel, and what
    // stays is where the field was pushed from.
    Scene plain = scene;
    plain.unnudged.clear();
    std::array<f64, 3> sum{};
    for (int k = 0; k < 6; ++k) {
        Fields f = fields;
        Rng r = rng;
        Scene far = plain;
        far.eye = {0.0, 0.0, 0.0};
        far.eye[static_cast<std::size_t>(k / 2)] = k % 2 != 0 ? -1e8 : 1e8;
        RunOnce(f, far, r);
        if (const auto it = f.find(scene.unnudged); it != f.end())
            for (int i = 0; i < 3; ++i)
                sum[i] += it->second.v[i] / 6.0;
    }
    const bool ok = RunOnce(fields, plain, rng);
    if (const auto it = fields.find(scene.unnudged); it != fields.end())
        for (int i = 0; i < 3; ++i)
            it->second.v[i] = sum[i];
    return ok;
}

bool Evaluator::RunOnce(Fields& fields, const Scene& scene, Rng& rng) {
    std::fill(evaluated_.begin(), evaluated_.end(), 0);
    unsupported_.clear();
    generated_.clear();
    cursors_.clear();
    kicked_.clear();
    kickTimes_.clear();
    pending_.clear();
    handed_.clear();
    staged_.clear();
    filed_.clear();
    rays_.clear();
    killed_ = false;
    keys_ = 0;
    // Nodes in order: the format lists a node after its arguments, and a
    // statement's side effects (kill, kick) happen in statement order, which
    // is node order.
    for (std::size_t i = 0; i < program_.nodes.size(); ++i) {
        current_ = i;
        values_[i] = Eval(program_.nodes[i], fields, scene, rng);
        evaluated_[i] = 1;
    }
    current_ = std::size_t(-1);
    // A node that could not be run taints what reads it.
    if (!unsupported_.empty())
        for (std::size_t i = 0; i < program_.nodes.size(); ++i)
            for (const i32 a : program_.nodes[i].args)
                if (const auto it = index_.find(a);
                    it != index_.end() && (depends_[it->second] & kUnsupported) != 0)
                    depends_[i] |= kUnsupported;
    for (const corn_read::Stmt& s : program_.stmts) {
        if (s.op != corn_read::StmtOp::Store)
            continue;
        const auto it = index_.find(s.value);
        if (it != index_.end())
            fields[s.target] = values_[it->second];
    }
    return unsupported_.empty();
}

Value Evaluator::Eval(const DagNode& n, Fields& fields, const Scene& scene, Rng& rng) {
    const auto arg = [&](std::size_t k) -> const Value& {
        static const Value kZero{};
        if (k >= n.args.size())
            return kZero;
        const auto it = index_.find(n.args[k]);
        return it == index_.end() ? kZero : values_[it->second];
    };
    Value out;
    out.width = n.width;
    out.integral = n.integral;
    switch (n.op) {
    case NodeOp::Const:
        out.v[0] = n.value[0];
        out.width = 1;
        return out;
    case NodeOp::Vector:
        out.v = n.value;
        return out;
    case NodeOp::External: {
        if (n.name == "scene.dt")
            return Scalar(scene.dt);
        if (n.name == "scene.time")
            return Scalar(scene.time);
        if (n.name.rfind("__a_", 0) == 0) {
            if (const auto a = corn_read::AttributeValue(model_, n.name.substr(4))) {
                for (int k = 0; k < 4; ++k)
                    out.v[k] = (*a)[k];
                return out;
            }
            return out; // undeclared: 0
        }
        if (const auto it = fields.find(n.name); it != fields.end()) {
            Value v = it->second;
            v.width = n.width;
            v.integral = n.integral;
            return v;
        }
        return out; // a field not set yet: 0
    }
    case NodeOp::Swizzle: {
        const Value& a = arg(0);
        for (std::size_t k = 0; k < n.lanes.size() && k < 4; ++k) {
            const char c = n.lanes[k];
            switch (c) {
            case 'x':
            case 'r':
                out.v[k] = Lane(a, 0);
                break;
            case 'y':
            case 'g':
                out.v[k] = Lane(a, 1);
                break;
            case 'z':
            case 'b':
                out.v[k] = Lane(a, 2);
                break;
            case 'w':
            case 'a':
                out.v[k] = Lane(a, 3);
                break;
            case '1':
                out.v[k] = a.integral ? 1.0 : 1.0;
                break;
            default:
                out.v[k] = 0.0;
                break;
            }
        }
        out.width =
            static_cast<u8>(std::max<std::size_t>(1, std::min<std::size_t>(4, n.lanes.size())));
        out.integral = a.integral;
        return out;
    }
    case NodeOp::Convert: {
        const Value& a = arg(0);
        for (std::size_t k = 0; k < 4; ++k) {
            const f64 x = Lane(a, k);
            out.v[k] = n.integral && !a.integral ? static_cast<f64>(AsI32(x)) : x;
            if (n.type.rfind("bool", 0) == 0)
                out.v[k] = x != 0.0 ? 1.0 : 0.0;
        }
        return out;
    }
    case NodeOp::Reinterpret: {
        // The same bits read as another type: between a float and an integer
        // they change; between two float types (a vector read as an
        // orientation) or two integer ones they are the value as it was.
        const Value& a = arg(0);
        for (std::size_t k = 0; k < 4; ++k)
            out.v[k] = n.integral == a.integral ? Lane(a, k)
                       : n.integral             ? BitsOfFloat(Lane(a, k))
                                                : FloatBitsOf(Lane(a, k));
        return out;
    }
    case NodeOp::Construct: {
        std::size_t k = 0;
        for (std::size_t i = 0; i < n.args.size(); ++i) {
            const Value& a = arg(i);
            for (std::size_t j = 0; j < std::max<u8>(1, a.width) && k < 4; ++j)
                out.v[k++] = Lane(a, j);
        }
        return out;
    }
    case NodeOp::Binary: {
        const Value& a = arg(0);
        const Value& b = arg(1);
        const bool ints = a.integral && b.integral;
        const std::string& o = n.oper;
        const std::size_t w = std::max<std::size_t>({1, a.width, b.width});
        out.width = static_cast<u8>(std::min<std::size_t>(4, std::max<std::size_t>(w, n.width)));
        for (std::size_t k = 0; k < 4; ++k) {
            const f64 x = Lane(a, k);
            const f64 y = Lane(b, k);
            f64 r = 0.0;
            if (o == "+")
                r = x + y;
            else if (o == "-")
                r = x - y;
            else if (o == "*")
                r = x * y;
            else if (o == "/")
                r = ints ? (AsI32(y) != 0 ? static_cast<f64>(AsI32(x) / AsI32(y)) : 0.0) : x / y;
            else if (o == "%")
                r = ints ? (AsI32(y) != 0 ? static_cast<f64>(AsI32(x) % AsI32(y)) : 0.0)
                         : std::fmod(x, y);
            else if (o == "&")
                r = (n.type.rfind("bool", 0) == 0) ? ((x != 0 && y != 0) ? 1.0 : 0.0)
                                                   : static_cast<f64>(AsI32(x) & AsI32(y));
            else if (o == "|")
                r = (n.type.rfind("bool", 0) == 0) ? ((x != 0 || y != 0) ? 1.0 : 0.0)
                                                   : static_cast<f64>(AsI32(x) | AsI32(y));
            else if (o == "==")
                r = x == y;
            else if (o == "!=")
                r = x != y;
            else if (o == "<")
                r = x < y;
            else if (o == "<=")
                r = x <= y;
            else if (o == ">")
                r = x > y;
            else if (o == ">=")
                r = x >= y;
            else
                Note("binary " + o);
            out.v[k] = r;
        }
        return out;
    }
    case NodeOp::Unary: {
        const Value& a = arg(0);
        for (std::size_t k = 0; k < 4; ++k) {
            const f64 x = Lane(a, k);
            if (n.oper == "-")
                out.v[k] = -x;
            else if (n.oper == "!")
                out.v[k] = n.type.rfind("bool", 0) == 0 ? (x == 0.0 ? 1.0 : 0.0)
                                                        : static_cast<f64>(~AsI32(x));
            else
                Note("unary " + n.oper);
        }
        return out;
    }
    case NodeOp::Select: {
        const Value& c = arg(0);
        const Value& a = arg(1);
        const Value& b = arg(2);
        for (std::size_t k = 0; k < 4; ++k)
            out.v[k] = Lane(c, k) != 0.0 ? Lane(a, k) : Lane(b, k);
        return out;
    }
    case NodeOp::Math: {
        const Value& a = arg(0);
        const Value& b = arg(1);
        const Value& c = arg(2);
        const std::string& m = n.name;
        if (m == "dot") {
            f64 s = 0.0;
            const std::size_t w = std::max<std::size_t>(a.width, b.width);
            for (std::size_t k = 0; k < w && k < 4; ++k)
                s += Lane(a, k) * Lane(b, k);
            return Scalar(s);
        }
        if (m == "radians.sincos")
            return Vec({std::sin(Lane(a, 0)), std::cos(Lane(a, 0))});
        if (m == "all") {
            bool all = true;
            for (std::size_t k = 0; k < std::max<u8>(1, a.width); ++k)
                all = all && Lane(a, k) != 0.0;
            return Scalar(all ? 1.0 : 0.0);
        }
        for (std::size_t k = 0; k < 4; ++k) {
            const f64 x = Lane(a, k);
            const f64 y = Lane(b, k);
            f64 r = 0.0;
            if (m == "rcp" || m == "fast.rcp")
                r = 1.0 / x;
            else if (m == "saturate")
                r = std::clamp(x, 0.0, 1.0);
            else if (m == "exp" || m == "fast.exp")
                r = std::exp(x);
            else if (m == "sqrt")
                r = std::sqrt(std::max(0.0, x));
            else if (m == "rsqrt")
                r = 1.0 / std::sqrt(x);
            else if (m == "frac" || m == "_frac_unsigned")
                r = x - std::floor(x);
            else if (m == "abs")
                r = std::abs(x);
            else if (m == "sign")
                r = x > 0 ? 1.0 : (x < 0 ? -1.0 : 0.0);
            else if (m == "min")
                r = std::min(x, y);
            else if (m == "max")
                r = std::max(x, y);
            else if (m == "lerp")
                r = x + (y - x) * Lane(c, k);
            else if (m == "isfinite")
                r = std::isfinite(x) ? 1.0 : 0.0;
            else if (m == "radians.sin")
                r = std::sin(x);
            else if (m == "radians.cos")
                r = std::cos(x);
            else if (m == "floor")
                r = std::floor(x);
            else if (m == "ceil")
                r = std::ceil(x);
            else {
                Note("math " + m);
                r = x;
            }
            out.v[k] = r;
        }
        return out;
    }
    case NodeOp::Call:
        return Call(n, fields, scene, rng);
    default:
        Note("op " + n.type);
        return out;
    }
}

Value Evaluator::Call(const DagNode& n, Fields& fields, const Scene& scene, Rng& rng) {
    const auto arg = [&](std::size_t k) -> const Value& {
        static const Value kZero{};
        if (k >= n.args.size())
            return kZero;
        const auto it = index_.find(n.args[k]);
        return it == index_.end() ? kZero : values_[it->second];
    };
    Value out;
    out.width = n.width;
    out.integral = n.integral;
    const std::string& c = n.name;

    if (!n.object.empty()) {
        const corn_read::Sampler* s = layer_.FindSampler(n.object);
        const corn_read::SamplerKind kind =
            s != nullptr ? s->kind : corn_read::SamplerKind::Unknown;
        if (kind == corn_read::SamplerKind::Curve && c == "sample") {
            const std::array<f32, 4> v = s->curve.Sample(static_cast<f32>(Lane(arg(0), 0)));
            for (int k = 0; k < 4; ++k)
                out.v[k] = v[k];
            return out;
        }
        if (kind == corn_read::SamplerKind::Shape && c == "samplePosition") {
            std::array<f64, 3> p{};
            if (!SampleShape(s->shape, rng, p))
                Note("shape " + std::to_string(static_cast<u32>(s->shape.type)));
            if (scene.pins != nullptr)
                if (const auto pin = scene.pins->find(n.object); pin != scene.pins->end())
                    p = pin->second;
            p = RotateEuler(p, s->shape.euler);
            for (int k = 0; k < 3; ++k)
                out.v[k] = p[k] * s->shape.scale[k] + s->shape.position[k];
            out.width = 3;
            return out;
        }
        if (kind == corn_read::SamplerKind::EventStream && c == "duration") {
            const f64 d = s->eventTimes.empty() ? 0.0 : s->eventTimes.back();
            return Scalar(d);
        }
        // Events: a spawn is the count its generator made, once kicked.
        if (c == "initPayload") {
            // The generator's i32x3 carries its key in lane 2.
            return Scalar(Lane(arg(n.args.size() > 1 ? 1 : 0), 2), true);
        }
        if (c == "kick") {
            const i64 key = static_cast<i64>(Lane(arg(0), 0));
            u32 count = 0;
            if (const auto it = generated_.find(key); it != generated_.end())
                kicked_[n.object] += count = it->second;
            if (count > 0 && !kickTimes_.contains(n.object)) {
                // A step's window runs from its dt down to 0; a spawn (init)
                // sits at one moment, the time it was born with.
                const auto cursor = cursors_.find(key);
                const f64 at = cursor != cursors_.end() ? cursor->second : 0.0;
                kickTimes_[n.object] = scene.dt * (program_.stage == "init" ? 1.0 : 1.0 - at);
            }
            // What it hands its spawns, each element by its declared name.
            if (const auto p = pending_.find(n.object); p != pending_.end()) {
                if (count > 0) {
                    const std::string_view name =
                        std::string_view(n.object).substr(n.object.rfind("__e_", 0) == 0 ? 4 : 0);
                    const corn_read::EventDecl* decl = nullptr;
                    for (const corn_read::EventDecl& d : layer_.eventDecls)
                        if (d.name == name || d.name == n.object)
                            decl = &d;
                    Handing h{n.object, count, {}};
                    for (const auto& [index, value] : p->second)
                        if (decl != nullptr && index < decl->payload.size())
                            h.elements[decl->payload[index]] = value;
                    handed_.push_back(std::move(h));
                }
                pending_.erase(p);
            }
            return out;
        }
        // A spatial layer stages a place (handle, place, payload id) and
        // files it under a key (handle, key), as cornflakes' `insert` does.
        const bool spatial =
            std::any_of(program_.externals.begin(), program_.externals.end(),
                        [&](const corn_read::External& e) { return e.is == "spatial" && e.name == n.object; });
        if (spatial && c == "appendPayload") {
            staged_[n.object] = arg(1);
            return arg(0);
        }
        if (spatial && c == "insert") {
            const auto it = staged_.find(n.object);
            filed_.push_back({n.object, it != staged_.end() ? it->second : arg(1), arg(1)});
            return out;
        }
        if (c == "appendPayload" && n.args.size() >= 3) {
            pending_[n.object][static_cast<u32>(Lane(arg(1), 0))] = arg(2);
            return arg(0);
        }
        if (c == "appendPayload" || c == "allocatePayload" || c == "insert")
            return out;
        if (kind == corn_read::SamplerKind::EventStream && c == "generate") {
            // The root timeline: a burst at each listed time inside the window,
            // the first placed where its event falls in it (the game's
            // EventStream; the root template's times leave it the rest).
            u32 count = 0;
            f64 cursor = 1.0;
            const f64 t0 = scene.effectAge - scene.dt;
            for (const f32 t : s->eventTimes)
                if (t >= t0 && t < scene.effectAge) {
                    if (count++ == 0 && scene.dt > 0.0)
                        cursor = std::min((t - t0) / scene.dt, 1.0);
                }
            const i64 key = keys_++;
            generated_[key] = count;
            cursors_[key] = cursor;
            out = Vec({0.0, static_cast<f64>(count), static_cast<f64>(key)});
            out.integral = true;
            return out;
        }
        // A spatial-layer query is dropped (D§9.7): it finds nothing.
        if (c == "closestF3" || c.rfind("sumKernel", 0) == 0)
            return out;
        // Turbulence as cornflakes builds and samples its procedural field
        // (`buildTurbulenceSampler`, `sampleTurbulenceToReg`); a vector
        // field's is not read.
        if (scene.turbulence && kind == corn_read::SamplerKind::Turbulence && c == "sample" &&
            s->Number("DataSource", 0.0) != 1.0) {
            namespace cf = ::whiteout::cornflakes;
            cf::SamplerTurbulence tb;
            const auto number = [&](std::string_view field, f64 fallback) {
                return static_cast<f32>(s->Number(field, fallback));
            };
            tb.strength = number("Strength", 0.1);
            tb.wavelength = number("Wavelength", 0.5);
            tb.globalScale = number("GlobalScale", 1.0);
            tb.lacunarity = number("Lacunarity", 0.5);
            tb.gain = number("Gain", 0.5);
            tb.gainMultiplier = number("GainMultiplier", 1.0);
            tb.octaves = static_cast<u32>(s->Number("Octaves", 2.0));
            tb.interpolator = static_cast<u32>(s->Number("Interpolator", 1.0));
            tb.seed = static_cast<u32>(s->Number("InitialSeed", 1114229502.0));
            tb.timeScale = number("TimeScale", 0.0);
            tb.timeBase = number("TimeBase", 0.0);
            tb.timeRandomVariation = number("TimeRandomVariation", 0.5);
            std::array<f32, cf::kTurbulenceGradientCount> basis{}, spin{}, grads{};
            cf::generateTurbulenceBasis(tb.seed, tb.timeRandomVariation, basis, spin);
            cf::rotateTurbulenceBasis(basis, spin, 0.0f, grads);
            tb.rigidBasis = basis;
            tb.spinRate = spin;
            tb.gradients = grads;
            const Value& at = arg(0);
            const cf::Float3 v = cf::sampleTurbulenceVelocity(
                tb,
                cf::Float3{static_cast<f32>(Lane(at, 0)), static_cast<f32>(Lane(at, 1)),
                           static_cast<f32>(Lane(at, 2))},
                static_cast<f32>(scene.effectAge));
            out = Vec({v.x, v.y, v.z});
            return out;
        }
        // A calm scene: turbulence is still.
        if (scene.calm && kind == corn_read::SamplerKind::Turbulence)
            return out;
        Note("call " + n.object + "." + c);
        return out;
    }

    // A calm scene: every ray misses, as cornflakes' `scene.intersect` returns
    // with nothing hit (the normal +x, the distance infinite). With a ground,
    // (origin, dir, length, enabled) hits its plane as `PlaneSceneQuery` does.
    if ((scene.calm || scene.ground) && c.rfind("scene.intersect", 0) == 0) {
        out.v = {1.0, 0.0, 0.0, std::numeric_limits<f64>::infinity()};
        out.width = 4;
        if (n.args.size() >= 3) {
            const f64 length = Lane(arg(2), 0) > 0.0 ? Lane(arg(2), 0) : 1.0;
            Ray ray;
            for (std::size_t k = 0; k < 3; ++k) {
                ray.from[k] = Lane(arg(0), k);
                ray.to[k] = ray.from[k] + Lane(arg(1), k) * length;
            }
            rays_.push_back(ray);
        }
        if (scene.ground && n.args.size() >= 4 && Lane(arg(3), 0) != 0.0)
            if (const f64 dz = Lane(arg(1), 2); dz != 0.0) {
                const f64 t = (*scene.ground - Lane(arg(0), 2)) / dz;
                if (t >= 0.0 && t <= 1.0 && t < Lane(arg(2), 0))
                    out.v = {0.0, 0.0, 1.0, t};
            }
        return out;
    }

    if (c == "rand") {
        const Value& lo = arg(0);
        const Value& hi = arg(1);
        const std::size_t w = std::max<std::size_t>({1, n.width, lo.width, hi.width});
        for (std::size_t k = 0; k < w && k < 4; ++k)
            out.v[k] = Lane(lo, k) + (Lane(hi, k) - Lane(lo, k)) * rng.Uniform();
        out.width = static_cast<u8>(std::min<std::size_t>(4, w));
        return out;
    }
    if (c == "vrand") {
        const f64 phi = rng.Uniform() * kTwoPi;
        const f64 cosT = 1.0 - 2.0 * rng.Uniform();
        const f64 sinT = std::sqrt(std::max(0.0, 1.0 - cosT * cosT));
        f64 r = 1.0;
        if (n.args.size() >= 2) {
            const f64 a = std::max(0.0, Lane(arg(0), 0));
            const f64 b = std::max(0.0, Lane(arg(1), 0));
            const f64 r3min = std::pow(std::min(a, b), 3.0);
            const f64 r3max = std::pow(std::max(a, b), 3.0);
            r = std::cbrt(r3min + (r3max - r3min) * rng.Uniform());
        }
        // As the VM lays it out: the polar axis is y.
        return Vec({sinT * std::cos(phi) * r, cosT * r, sinT * std::sin(phi) * r});
    }
    if (c == "generate") {
        // generate(accumulator, offset, interval, start, end): the carry rides
        // lane 0 as a float's bits, the running total lane 1.
        const Value& acc = arg(0);
        const f64 carry = FloatBitsOf(Lane(acc, 0));
        const f64 offset = Lane(arg(1), 0);
        const f64 interval = Lane(arg(2), 0);
        const i32 prior = AsI32(Lane(acc, 1));
        u32 count = 0;
        f64 newCarry = std::isfinite(carry) ? carry : 0.0;
        f64 cursor = 0.0;
        if (interval > 1e-12) {
            const f64 perStep = offset * (1.0 / interval);
            const f64 total = std::max(0.0, newCarry + perStep);
            if (total > 1e-10)
                count = static_cast<u32>(static_cast<f32>(total));
            // The first spawn's place in the frame: one step past the carry,
            // inside the generate's [start, end] of the frame.
            if (perStep > 1e-8) {
                const f64 start = std::isfinite(Lane(arg(3), 0)) ? Lane(arg(3), 0) : 0.0;
                const f64 end = std::isfinite(Lane(arg(4), 0)) ? Lane(arg(4), 0) : 0.0;
                cursor = start + (end - start) * std::min((1.0 - newCarry) / perStep, 1.0);
            }
            newCarry = total - std::floor(total);
        }
        const i64 key = keys_++;
        generated_[key] = count;
        cursors_[key] = cursor;
        out = Vec({BitsOfFloat(newCarry), static_cast<f64>(prior + static_cast<i32>(count)),
                   static_cast<f64>(key)});
        out.integral = true;
        return out;
    }
    if (c == "trigger") {
        const u32 fire = Lane(arg(0), 0) != 0.0 ? 1u : 0u;
        const i64 key = keys_++;
        generated_[key] = fire;
        cursors_[key] = std::clamp(Lane(arg(1), 0), 0.0, 1.0);
        out = Vec({0.0, static_cast<f64>(fire), static_cast<f64>(key)});
        out.integral = true;
        return out;
    }
    if (c == "self.kill") {
        if (Lane(arg(0), 0) != 0.0)
            killed_ = true;
        return out;
    }
    if (c == "effect.age")
        return Scalar(std::max(0.0, scene.effectAge));
    if (c == "effect.isRunning")
        return Scalar(scene.running ? 1.0 : 0.0, true);
    if (c == "effect.position")
        return Vec({scene.emitter.t[0], scene.emitter.t[1], scene.emitter.t[2]});
    if (c == "effect.axisUp" || c == "effect.axisSide" || c == "effect.axisForward") {
        const int col = c == "effect.axisSide" ? 0 : (c == "effect.axisForward" ? 1 : 2);
        return Vec({scene.emitter.r[0][col], scene.emitter.r[1][col], scene.emitter.r[2][col]});
    }
    if (c.rfind("xform_", 0) == 0) {
        const bool point = c.find("_f_") != std::string::npos;
        u32 mask = kFilter | (kSpaceLocalBit << kSpaceEnterShift);
        if (n.args.size() >= 2) {
            const i32 mv = AsI32(Lane(arg(1), 0));
            if (mv != 0)
                mask = static_cast<u32>(mv);
        }
        const u32 filter = mask & kFilter;
        const u32 enter = (mask >> kSpaceEnterShift) & kSpaceMask;
        const u32 leave = (mask >> kSpaceLeaveShift) & kSpaceMask;
        const std::array<f64, 3> in = Xyz(arg(0));
        std::array<f64, 3> v = in;
        const bool bothLocal = (enter & kSpaceLocalBit) != 0 && (leave & kSpaceLocalBit) != 0;
        if (enter != leave && !bothLocal) {
            const bool toWorld = (enter & kSpaceLocalBit) != 0;
            const bool toLocal = (leave & kSpaceLocalBit) != 0;
            if (toWorld && !toLocal && scene.handedAt && program_.stage == "init") {
                // cornflakes' payload path: the handed turn, then the handed place.
                if ((filter & kFilterQ) != 0 && scene.handedTurns)
                    v = ApplyFrame(scene.emitter, in, kFilterQ, point, false);
                if (point && (filter & kFilterT) != 0) {
                    const std::array<f64, 3> at =
                        ApplyFrame(scene.emitter, *scene.handedAt, kFilter, true, false);
                    for (int k = 0; k < 3; ++k)
                        v[k] += at[k];
                }
            } else if (toWorld || toLocal) {
                v = ApplyFrame(scene.emitter, in, filter, point, !toWorld);
            }
        }
        return Vec({v[0], v[1], v[2]});
    }
    if (c == "view.position")
        return Vec({scene.eye[0], scene.eye[1], scene.eye[2]});
    if (c.rfind("scene.orientation", 0) == 0) {
        // The turn of +z onto the forward (cornflakes' dispatchSceneOrientation).
        const std::array<f64, 3> f = Xyz(arg(0));
        f64 q[4] = {-f[1], f[0], 0.0, 1.0 + f[2]};
        const f64 m = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        if (m < 1e-6)
            return Vec({1.0, 0.0, 0.0, 0.0});
        return Vec({q[0] / m, q[1] / m, q[2] / m, q[3] / m});
    }
    if (c == "rgb2hsv") {
        const Value& a = arg(0);
        const f64 r = Lane(a, 0), g = Lane(a, 1), b = Lane(a, 2);
        const f64 vmax = std::max({r, g, b});
        const f64 vmin = std::min({r, g, b});
        const f64 d = vmax - vmin;
        f64 h = 0.0, s = 0.0;
        if (d > 1e-6) {
            if (vmax == r) {
                h = (g - b) / d;
                if (h < 0.0)
                    h += 6.0;
            } else if (vmax == g) {
                h = 2.0 + (b - r) / d;
            } else {
                h = 4.0 + (r - g) / d;
            }
            h /= 6.0;
            s = d / vmax;
        }
        return Vec({h, s, vmax, a.width >= 4 ? Lane(a, 3) : 1.0});
    }
    if (c == "hsv2rgb") {
        const Value& a = arg(0);
        const f64 h = Lane(a, 0);
        const f64 s = std::clamp(Lane(a, 1), 0.0, 1.0);
        const f64 v = std::max(0.0, Lane(a, 2));
        const auto frac = [](f64 x) { return x - std::floor(x); };
        const f64 rx = std::clamp(std::abs(frac(h + 1.0) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
        const f64 ry = std::clamp(std::abs(frac(h + 2.0 / 3.0) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
        const f64 rz = std::clamp(std::abs(frac(h + 1.0 / 3.0) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
        return Vec({v * (1.0 + (rx - 1.0) * s), v * (1.0 + (ry - 1.0) * s),
                    v * (1.0 + (rz - 1.0) * s), a.width >= 4 ? Lane(a, 3) : 1.0});
    }
    if (c == "radians.rotate") {
        const std::array<f64, 3> v = Xyz(arg(0));
        std::array<f64, 3> ax = Xyz(arg(1));
        const f64 ang = Lane(arg(2), 0);
        const f64 len = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
        for (f64& x : ax)
            x /= std::max(len, 1e-12);
        const f64 co = std::cos(ang), si = std::sin(ang);
        const f64 d = ax[0] * v[0] + ax[1] * v[1] + ax[2] * v[2];
        const std::array<f64, 3> cr{ax[1] * v[2] - ax[2] * v[1], ax[2] * v[0] - ax[0] * v[2],
                                    ax[0] * v[1] - ax[1] * v[0]};
        return Vec({v[0] * co + cr[0] * si + ax[0] * d * (1 - co),
                    v[1] * co + cr[1] * si + ax[1] * d * (1 - co),
                    v[2] * co + cr[2] * si + ax[2] * d * (1 - co)});
    }
    if (c == "rotate") {
        const std::array<f64, 3> v = Xyz(arg(0));
        const Value& q = arg(1);
        const std::array<f64, 3> qv{Lane(q, 0), Lane(q, 1), Lane(q, 2)};
        const f64 qw = Lane(q, 3);
        const std::array<f64, 3> t{2 * (qv[1] * v[2] - qv[2] * v[1]),
                                   2 * (qv[2] * v[0] - qv[0] * v[2]),
                                   2 * (qv[0] * v[1] - qv[1] * v[0])};
        return Vec({v[0] + qw * t[0] + (qv[1] * t[2] - qv[2] * t[1]),
                    v[1] + qw * t[1] + (qv[2] * t[0] - qv[0] * t[2]),
                    v[2] + qw * t[2] + (qv[0] * t[1] - qv[1] * t[0])});
    }
    if (c == "orientation_axisSide" || c == "orientation_axisForward" ||
        c == "orientation_axisUp") {
        // The quaternion's x, -y or z axis: the game's coordinate frame 1
        // (`pkSystem::Init`) makes forward its -y.
        const Value& q = arg(0);
        const f64 x = Lane(q, 0), y = Lane(q, 1), z = Lane(q, 2), w = Lane(q, 3);
        if (c == "orientation_axisSide")
            return Vec({1 - 2 * (y * y + z * z), 2 * (x * y + w * z), 2 * (x * z - w * y)});
        if (c == "orientation_axisForward")
            return Vec({-2 * (x * y - w * z), -(1 - 2 * (x * x + z * z)), -2 * (y * z + w * x)});
        return Vec({2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)});
    }
    if (c == "orientation_mult") {
        const Value& a = arg(0);
        const Value& b = arg(1);
        const f64 ax = Lane(a, 0), ay = Lane(a, 1), az = Lane(a, 2), aw = Lane(a, 3);
        const f64 bx = Lane(b, 0), by = Lane(b, 1), bz = Lane(b, 2), bw = Lane(b, 3);
        return Vec({aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                    aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz});
    }
    if (c.rfind("extractPayloadElement", 0) == 0) {
        // The element is named by the root payload's declaration at its index.
        const u32 index = n.args.empty() ? 0u : static_cast<u32>(Lane(arg(0), 0));
        const std::string name = index < layer_.rootPayload.size() ? layer_.rootPayload[index] : "";
        if (name == "Position" && scene.handedAt) {
            const std::array<f64, 3> w =
                ApplyFrame(scene.emitter, *scene.handedAt, kFilter, true, false);
            return Vec({w[0], w[1], w[2]});
        }
        if (name == "Orientation" && scene.handedTurns)
            return Vec({0.0, 0.0, 0.0, 1.0});
        if (c.rfind("extractPayloadElementI", 0) == 0 && scene.spawnIndex)
            return Scalar(*scene.spawnIndex, true);
        if (scene.payload && !name.empty())
            if (const std::optional<Value> v = scene.payload(name))
                return *v;
        return out;
    }
    // An element as its kick hands it: its first value (a lerp toward the
    // second over the spawns is not read).
    if (c == "buildPayloadElement")
        return n.args.size() >= 2 ? arg(1) : out;
    Note("call " + c);
    return out;
}

// ---------------------------------------------------------------------------
// Classification
// ---------------------------------------------------------------------------

const char* FormName(Form form) {
    switch (form) {
    case Form::Constant:
        return "constant";
    case Form::AffineRandom:
        return "affine in one draw";
    case Form::LifeCurve:
        return "life curve";
    case Form::LifeTimesRandom:
        return "life curve x draw";
    case Form::LinePerParticle:
        return "a line per particle";
    case Form::PerParticle:
        return "each particle its own curve";
    case Form::Unclassified:
        return "unclassified";
    }
    return "?";
}

namespace {

/// What @p bits name, for a reason: "the clock and the camera".
std::string ReadsWhat(u32 bits) {
    std::vector<std::string> parts;
    if (bits & kWorld)
        parts.emplace_back("the world");
    if (bits & kClock)
        parts.emplace_back("the clock");
    if (bits & kCamera)
        parts.emplace_back("the camera");
    if (bits & kPayload)
        parts.emplace_back("the parent's payload");
    if (bits & kUnsupported)
        parts.emplace_back("an operation the evaluator does not run");
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i)
        out += (i == 0 ? "" : i + 1 == parts.size() ? " and " : ", ") + parts[i];
    return out;
}

struct Particle {
    Fields fields;
    f64 life = 0.0; ///< seconds; infinity when immortal
};

/// One particle born: the init program run with seed @p seed; the @p index-th
/// of @p handed's places where its spawner hands one.
bool Birth(const corn_read::EffectModel& model, const corn_read::Layer& layer, Evaluator* init,
           Rng rng, Particle& p, const Scene& scene, const HandedPlaces& handed = {},
           std::size_t index = 0) {
    p.fields.clear();
    p.fields["self.lifeRatio"] = Scalar(0.0);
    bool ok = true;
    if (init != nullptr && !handed.at.empty()) {
        Scene at = scene;
        at.handedAt = handed.at[index % handed.at.size()];
        at.handedTurns = handed.turns;
        ok = init->Run(p.fields, at, rng);
    } else if (init != nullptr) {
        ok = init->Run(p.fields, scene, rng);
    }
    const auto it = p.fields.find("self.invLife");
    const f64 inv = it != p.fields.end() ? it->second.v[0] : 0.0;
    p.life = inv > 0.0 && std::isfinite(inv) ? 1.0 / inv : std::numeric_limits<f64>::infinity();
    (void)model;
    (void)layer;
    return ok;
}

bool Close(const Lanes& a, const Lanes& b, u8 w, f64 tol) {
    for (std::size_t k = 0; k < w && k < 4; ++k) {
        const f64 scale = std::max({1.0, std::abs(a[k]), std::abs(b[k])});
        if (!(std::abs(a[k] - b[k]) <= tol * scale))
            return false;
    }
    return true;
}

/// Is every sample one point of lo + (hi − lo)·u for a single scalar u? Fits
/// the line through the extremes of the lane with the widest range and checks
/// every other lane against it.
bool AffineInOne(const std::vector<Lanes>& samples, u8 w, f64 tol, Lanes& lo, Lanes& hi) {
    if (samples.empty())
        return false;
    std::size_t lead = 0;
    f64 widest = -1.0;
    for (std::size_t k = 0; k < w && k < 4; ++k) {
        f64 mn = samples[0][k], mx = samples[0][k];
        for (const Lanes& s : samples) {
            mn = std::min(mn, s[k]);
            mx = std::max(mx, s[k]);
        }
        if (mx - mn > widest) {
            widest = mx - mn;
            lead = k;
        }
    }
    std::size_t iMin = 0, iMax = 0;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        if (samples[i][lead] < samples[iMin][lead])
            iMin = i;
        if (samples[i][lead] > samples[iMax][lead])
            iMax = i;
    }
    lo = samples[iMin];
    hi = samples[iMax];
    const f64 span = hi[lead] - lo[lead];
    if (span <= 0.0)
        return true;
    for (const Lanes& s : samples) {
        const f64 u = (s[lead] - lo[lead]) / span;
        Lanes predicted{};
        for (std::size_t k = 0; k < 4; ++k)
            predicted[k] = lo[k] + (hi[k] - lo[k]) * u;
        if (!Close(s, predicted, w, tol))
            return false;
    }
    return true;
}

} // namespace

Lanes StreamReading::At(f64 lifeRatio) const {
    if (table.empty())
        return lo;
    const auto it = std::upper_bound(at.begin(), at.end(), lifeRatio);
    if (it == at.begin())
        return table.front();
    if (it == at.end())
        return table.back();
    const std::size_t i = static_cast<std::size_t>(it - at.begin());
    const f64 u = (lifeRatio - at[i - 1]) / (at[i] - at[i - 1]);
    Lanes v{};
    for (std::size_t k = 0; k < 4; ++k)
        v[k] = table[i - 1][k] + (table[i][k] - table[i - 1][k]) * u;
    return v;
}

std::vector<u32> IndicesHanded(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                               u32 window) {
    constexpr f64 dt = 1.0 / 30.0;
    constexpr u32 kSeeds = 8;
    constexpr std::size_t kMost = 240;
    // Past a few an instance, a count running on over them stands in: an
    // every-Nth pattern reads the same, and the times it fires stay spread.
    constexpr std::size_t kFew = 8;
    std::vector<u32> out;
    std::size_t instances = 0;
    for (const i32 e : layer.parentEvents) {
        if (e < 0 || static_cast<std::size_t>(e) >= model.eventSlots.size())
            continue;
        const corn_read::EventSlot& slot = model.eventSlots[static_cast<std::size_t>(e)];
        if (slot.parentLayer < 0 || static_cast<std::size_t>(slot.parentLayer) >= model.layers.size())
            continue;
        const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(slot.parentLayer)];
        for (u32 seed = 0; seed < kSeeds; ++seed) {
            u32 kicks = 0;
            const auto count = [&](const Evaluator& ev) {
                for (const auto& [event, n] : ev.Kicked())
                    if (event == slot.name || event == "__e_" + slot.name || ev.Kicked().size() == 1)
                        kicks += n;
            };
            Scene scene;
            scene.calm = true;
            Fields fields;
            fields["self.lifeRatio"] = Scalar(0.0);
            Rng rng(0x5EEDull + seed);
            if (spawner.init) {
                Evaluator init(model, spawner, *spawner.init);
                init.Run(fields, scene, rng);
                count(init);
            }
            bool dies = !spawner.evolve;
            if (spawner.evolve) {
                Evaluator evolve(model, spawner, *spawner.evolve);
                const auto inv = fields.find("self.invLife");
                const f32 lifeStep =
                    static_cast<f32>(dt) * static_cast<f32>(inv != fields.end() ? inv->second.v[0] : 0.0);
                const bool writesLife = spawner.evolve->StoreOf("self.lifeRatio") >= 0;
                f32 lifeRatio = 0.0f;
                for (u32 f = 0; f < window && !dies; ++f) {
                    scene.dt = dt;
                    scene.time = scene.effectAge = (f + 1) * dt;
                    lifeRatio = std::min(1.0f, lifeRatio + lifeStep);
                    fields["self.lifeRatio"] = Scalar(lifeRatio);
                    evolve.Run(fields, scene, rng);
                    count(evolve);
                    if (writesLife)
                        lifeRatio = static_cast<f32>(std::min(fields["self.lifeRatio"].v[0], 1.0));
                    dies = evolve.Killed() || !(lifeRatio < 1.0f);
                }
            }
            if (!dies)
                return {};
            ++instances;
            for (u32 i = 0; i < kicks; ++i)
                out.push_back(i);
        }
    }
    if (instances == 0 || out.size() > kFew * instances)
        return {};
    // Evenly thinned, each index keeping its share.
    if (out.size() > kMost) {
        std::vector<u32> thinned;
        for (std::size_t i = 0; i < kMost; ++i)
            thinned.push_back(out[i * out.size() / kMost]);
        out = std::move(thinned);
    }
    return out;
}

HandedPlaces HandedDown(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                        u32 instances, u32 depth) {
    HandedPlaces out;
    if (depth > kMostSpawners)
        return out;
    constexpr f64 dt = 1.0 / 30.0;
    // Each element's sum over the kicks that hand it, and their count.
    std::unordered_map<std::string, std::pair<Value, f64>> sums;
    for (const i32 e : layer.parentEvents) {
        if (e < 0 || static_cast<std::size_t>(e) >= model.eventSlots.size())
            continue;
        const corn_read::EventSlot& slot = model.eventSlots[static_cast<std::size_t>(e)];
        if (slot.parentLayer < 0 || static_cast<std::size_t>(slot.parentLayer) >= model.layers.size())
            continue;
        const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(slot.parentLayer)];
        bool hands = false;
        for (const corn_read::EventDecl& d : spawner.eventDecls)
            hands = hands || !d.payload.empty();
        if (!hands)
            continue;
        // Where its own spawner put it, and what it handed, for what it hands
        // on.
        const HandedPlaces above = HandedDown(model, spawner, instances, depth + 1);
        std::optional<Evaluator> init, evolve;
        if (spawner.init)
            init.emplace(model, spawner, *spawner.init);
        if (spawner.evolve)
            evolve.emplace(model, spawner, *spawner.evolve);
        const auto collect = [&](const Evaluator& ev) {
            for (const Evaluator::Handing& h : ev.Handed()) {
                if (h.event != slot.name && h.event != "__e_" + slot.name && ev.Kicked().size() > 1)
                    continue;
                for (const auto& [name, value] : h.elements) {
                    if (name == "Position" || name == "Orientation")
                        continue;
                    auto& [sum, n] = sums[name];
                    sum.width = value.width;
                    sum.integral = value.integral;
                    for (std::size_t l = 0; l < 4; ++l)
                        sum.v[l] += value.v[l] * h.count;
                    n += h.count;
                }
                const auto at = h.elements.find("Position");
                if (at == h.elements.end())
                    continue;
                out.turns = out.turns || h.elements.count("Orientation") != 0;
                for (u32 k = 0; k < h.count && out.at.size() < 4096; ++k)
                    out.at.push_back({at->second.v[0], at->second.v[1], at->second.v[2]});
            }
        };
        // Each instance from its birth, stepped as `StepSpawner` steps one,
        // the i-th its spawner's kicks hand: counted from 0 in each instance
        // of that spawner, where one dies.
        const std::vector<u32> indices = IndicesHanded(model, spawner);
        for (u32 i = 0; i < instances; ++i) {
            Scene scene;
            scene.calm = true;
            scene.spawnIndex = static_cast<f64>(indices.empty() ? i : indices[i % indices.size()]);
            if (!above.at.empty()) {
                scene.handedAt = above.at[i % above.at.size()];
                scene.handedTurns = above.turns;
            }
            if (!above.means.empty())
                scene.payload = [&above](std::string_view name) -> std::optional<Value> {
                    const auto it = above.means.find(std::string(name));
                    return it != above.means.end() ? std::optional<Value>(it->second)
                                                   : std::nullopt;
                };
            Fields fields;
            fields["self.lifeRatio"] = Scalar(0.0);
            Rng rng(0x5EEDull + i * 0x9E37ull);
            if (init) {
                init->Run(fields, scene, rng);
                collect(*init);
            }
            if (!evolve)
                continue;
            const auto inv = fields.find("self.invLife");
            const f64 invLife = inv != fields.end() ? inv->second.v[0] : 0.0;
            const bool writesLife = spawner.evolve->StoreOf("self.lifeRatio") >= 0;
            // In f32, as the runtime sums it (`StepSpawner`).
            f32 lifeRatio = 0.0f;
            const f32 lifeStep = static_cast<f32>(dt) * static_cast<f32>(invLife);
            for (u32 f = 0; f < 180; ++f) {
                scene.dt = dt;
                scene.time = scene.effectAge = (f + 1) * dt;
                lifeRatio = std::min(1.0f, lifeRatio + lifeStep);
                fields["self.lifeRatio"] = Scalar(lifeRatio);
                evolve->Run(fields, scene, rng);
                collect(*evolve);
                if (writesLife)
                    lifeRatio = static_cast<f32>(std::min(fields["self.lifeRatio"].v[0], 1.0));
                if (evolve->Killed() || !(lifeRatio < 1.0f))
                    break;
            }
        }
    }
    for (auto& [name, sum] : sums)
        if (sum.second > 0.0) {
            Value mean = sum.first;
            for (f64& x : mean.v)
                x /= sum.second;
            out.means[name] = mean;
        }
    return out;
}

std::string Calmed(const corn_read::Layer& layer) {
    bool collides = false, turbulent = false;
    if (layer.evolve)
        for (const corn_read::DagNode& n : layer.evolve->nodes) {
            collides = collides || n.name.rfind("scene.intersect", 0) == 0;
            const corn_read::Sampler* t = layer.FindSampler(n.object);
            turbulent = turbulent || (t != nullptr && t->kind == corn_read::SamplerKind::Turbulence);
        }
    return collides && turbulent ? "its collision (P3.6) and turbulence (P2.7)"
           : collides            ? "its collision with the scene (P3.6)"
           : turbulent           ? "its turbulence (P2.7)"
                                 : "";
}

LayerReading Classify(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                      const ClassifyOptions& options) {
    LayerReading out;
    const HandedPlaces handed =
        options.riding ? HandedPlaces{{{0.0, 0.0, 0.0}}, false} : HandedDown(model, layer);
    out.motion.handedTurns = handed.turns;
    std::optional<Evaluator> init, evolve;
    if (layer.init)
        init.emplace(model, layer, *layer.init);
    if (layer.evolve)
        evolve.emplace(model, layer, *layer.evolve);
    Scene scene;
    scene.calm = options.calm;
    // A rider's parent's elements, else the means of what its spawners hand.
    const std::unordered_map<std::string, Value>& payload =
        !options.payload.empty() ? options.payload : handed.means;
    if (!payload.empty())
        scene.payload = [&payload](std::string_view name) -> std::optional<Value> {
            const auto it = payload.find(std::string(name));
            return it != payload.end() ? std::optional<Value>(it->second) : std::nullopt;
        };
    // The drawn position, with any nudge toward the camera dropped (D§9.7).
    {
        std::string drawn = options.position;
        for (const corn_read::Renderer& r : layer.renderers)
            for (const corn_read::RendererInput& in : r.inputs)
                if (drawn.empty() && in.semantic == 0 && in.additional.empty())
                    drawn = in.field;
        const u32 reads =
            (init ? init->StoreDepends(drawn) : 0u) | (evolve ? evolve->StoreDepends(drawn) : 0u);
        if (!drawn.empty() && (reads & kCamera) != 0) {
            scene.unnudged = drawn;
            out.motion.nudged = true;
        }
    }

    // Births over seeds, then at corners of the draws (every draw low, every
    // draw high, and random mixes, which cover the corners of the few draws
    // one stream reads), so a range reads its ends rather than the sampled
    // extremes. Only the seeded births are a distribution.
    std::vector<Particle> born(options.seeds + std::max<u32>(2, options.corners));
    const auto birthRng = [&](std::size_t i) {
        Rng mixer(options.seed ^ (0xC0C0ull + i));
        const u64 mask = i == options.seeds ? 0ull : i == options.seeds + 1 ? ~0ull : mixer.Bits();
        return i < options.seeds ? Rng(options.seed + i * 0x9E37ull) : Rng::Corner(mask);
    };
    bool initOk = true;
    for (u32 i = 0; i < born.size(); ++i)
        initOk =
            Birth(model, layer, init ? &*init : nullptr, birthRng(i), born[i], scene, handed, i) && initOk;

    // Lifetime.
    {
        LifetimeReading& lt = out.lifetime;
        if (init && (init->StoreDepends("self.invLife") &
                     (kUnsupported | kPayload | kWorld | kField)) != 0) {
            lt.why = "the lifetime reads the parent's payload, the world or another field";
        } else if (!initOk && init && init->StoreDepends("self.invLife") != 0) {
            lt.why = "the init program runs an operation this evaluator does not";
        } else {
            lt.classified = true;
            lt.infinite = true;
            lt.lo = std::numeric_limits<f64>::infinity();
            lt.hi = 0.0;
            for (std::size_t i = 0; i < born.size(); ++i) {
                const Particle& p = born[i];
                if (!std::isfinite(p.life))
                    continue;
                lt.infinite = false;
                lt.lo = std::min(lt.lo, p.life);
                lt.hi = std::max(lt.hi, p.life);
                if (i < options.seeds)
                    lt.draws.push_back(p.life);
            }
            std::sort(lt.draws.begin(), lt.draws.end());
            if (lt.infinite)
                lt.lo = lt.hi = std::numeric_limits<f64>::infinity();
        }
    }
    // An immortal particle read over its age keeps a few alive: fewer births
    // stand for its draws, each stepped through the window (the export-time
    // budget).
    constexpr u32 kPersistSeeds = 64, kPersistCorners = 16;
    if (options.persist && out.lifetime.classified && out.lifetime.infinite &&
        (options.seeds > kPersistSeeds || options.corners > kPersistCorners)) {
        ClassifyOptions fewer = options;
        fewer.seeds = std::min(options.seeds, kPersistSeeds);
        fewer.corners = std::min(options.corners, kPersistCorners);
        return Classify(model, layer, fewer);
    }

    // Streams: every renderer input's field.
    std::vector<std::string> fieldsSeen;
    if (!options.fields.empty())
        fieldsSeen = options.fields;
    else
        for (const corn_read::Renderer& r : layer.renderers)
            for (const corn_read::RendererInput& in : r.inputs)
                if (!in.field.empty() &&
                    std::find(fieldsSeen.begin(), fieldsSeen.end(), in.field) == fieldsSeen.end())
                    fieldsSeen.push_back(in.field);

    // What a field depends on, through every field its stores read: a stream
    // that reads a state field depends on what that field's step reads.
    // Evaluated after the programs have run, so the unsupported bits are in.
    std::unordered_map<std::string, u32> memo;
    std::function<u32(const std::string&)> deepDepends = [&](const std::string& f) -> u32 {
        if (const auto it = memo.find(f); it != memo.end())
            return it->second;
        memo[f] = 0;
        u32 d = (init ? init->StoreDepends(f) : 0u) | (evolve ? evolve->StoreDepends(f) : 0u);
        for (Evaluator* e : {init ? &*init : nullptr, evolve ? &*evolve : nullptr}) {
            if (e == nullptr)
                continue;
            for (const std::string& g : e->StoreReads(f))
                if (g != f && g.rfind("self.", 0) != 0)
                    d |= deepDepends(g) & ~kField;
        }
        memo[f] = d;
        return d;
    };
    // An immortal particle (persist): each drawn stream over the age of a few
    // births, stepped at 30 Hz from the effect's start, where the rung's
    // births are, so the clock is the age. Past a settle, the smallest lag
    // each repeats at; the stream that swings most sets the window, which
    // starts at its low point so a pulse's peak falls mid-life. A stream that
    // repeats on another period reads as its mean.
    constexpr f64 kPersistStep = 1.0 / 30.0;
    struct PersistMean {
        Lanes mean{};
        std::string note;
        u8 width = 1;
    };
    std::unordered_map<std::string, PersistMean> persistMeans;
    LifetimeReading& lifetime = out.lifetime;
    if (options.persist && lifetime.classified && lifetime.infinite) {
        constexpr std::size_t kSettle = 300, kSteps = 901, kProbes = 4;
        const std::size_t probes = std::min(born.size(), kProbes);
        std::vector<std::vector<std::vector<Lanes>>> series(
            fieldsSeen.size(), std::vector<std::vector<Lanes>>(probes, std::vector<Lanes>(kSteps)));
        std::vector<u8> widths(fieldsSeen.size(), 1);
        bool ran = true;
        for (std::size_t i = 0; i < probes; ++i) {
            Particle p = born[i];
            Rng rng(options.seed ^ (0xA5A5ull + i));
            for (std::size_t k = 0; k < kSteps; ++k) {
                Scene step = scene;
                step.dt = k == 0 ? 0.0 : kPersistStep;
                step.time = step.effectAge = static_cast<f64>(k) * kPersistStep;
                p.fields["self.lifeRatio"] = Scalar(0.0);
                if (evolve)
                    ran = evolve->Run(p.fields, step, rng) && ran;
                for (std::size_t f = 0; f < fieldsSeen.size(); ++f)
                    if (const auto it = p.fields.find(fieldsSeen[f]); it != p.fields.end()) {
                        series[f][i][k] = it->second.v;
                        widths[f] = std::max(widths[f], it->second.width);
                    }
            }
        }
        // The smallest lag every probe of field @p f repeats at, past the
        // settle, within 1% of its swing; 0 when its swing is under 0.1% of
        // its peak; -1 when none. Against the swing, so a slow stream does
        // not pass at a short lag by changing little over it.
        const auto periodOf = [&](std::size_t f, f64& swing) -> i64 {
            f64 peak = 1e-9, range = 0.0;
            for (std::size_t l = 0; l < widths[f]; ++l) {
                f64 lo = 1e300, hi = -1e300;
                for (const auto& probe : series[f])
                    for (std::size_t k = kSettle; k < kSteps; ++k) {
                        peak = std::max(peak, std::abs(probe[k][l]));
                        lo = std::min(lo, probe[k][l]);
                        hi = std::max(hi, probe[k][l]);
                    }
                range = std::max(range, hi - lo);
            }
            swing = range / peak;
            if (range <= 1e-3 * peak)
                return 0;
            const auto repeats = [&](std::size_t lag) {
                for (const auto& probe : series[f])
                    for (std::size_t k = kSettle; k + lag < kSteps; ++k)
                        for (std::size_t l = 0; l < widths[f]; ++l)
                            if (std::abs(probe[k][l] - probe[k + lag][l]) > 0.01 * range)
                                return false;
                return true;
            };
            for (std::size_t lag = 2; kSettle + 2 * lag <= kSteps; ++lag)
                if (repeats(lag))
                    return static_cast<i64>(lag);
            return -1;
        };
        std::vector<i64> periods(fieldsSeen.size(), 0);
        std::vector<f64> swings(fieldsSeen.size(), 0.0);
        std::size_t lead = fieldsSeen.size();
        for (std::size_t f = 0; f < fieldsSeen.size(); ++f) {
            periods[f] = periodOf(f, swings[f]);
            if (periods[f] < 0 && lifetime.periodWhy.empty())
                lifetime.periodWhy = "its " + fieldsSeen[f] + " does not repeat within 10 s";
            if (periods[f] > 0 && (lead == fieldsSeen.size() || swings[f] > swings[lead]))
                lead = f;
        }
        if (!ran && lifetime.periodWhy.empty())
            lifetime.periodWhy = "its step runs an operation the evaluator does not";
        if (lifetime.periodWhy.empty() && options.window) {
            // The window a reading of every field found: no field leads here.
            lifetime.windowed = true;
            lifetime.period = options.window->first;
            lifetime.windowStart = options.window->second;
            lead = fieldsSeen.size();
        }
        if (lifetime.periodWhy.empty() && !options.window) {
            lifetime.windowed = true;
            lifetime.windowStart = static_cast<f64>(kSettle) * kPersistStep;
            if (lead < fieldsSeen.size()) {
                const std::size_t lag = static_cast<std::size_t>(periods[lead]);
                lifetime.period = static_cast<f64>(lag) * kPersistStep;
                // The lane that swings most, at its lowest over one period.
                const auto& probe = series[lead][0];
                std::size_t lane = 0;
                f64 widest = -1.0;
                for (std::size_t l = 0; l < widths[lead]; ++l) {
                    f64 mn = 1e300, mx = -1e300;
                    for (std::size_t k = kSettle; k < kSettle + lag; ++k) {
                        mn = std::min(mn, probe[k][l]);
                        mx = std::max(mx, probe[k][l]);
                    }
                    if (mx - mn > widest) {
                        widest = mx - mn;
                        lane = l;
                    }
                }
                std::size_t low = kSettle;
                for (std::size_t k = kSettle; k < kSettle + lag; ++k)
                    if (probe[k][lane] < probe[low][lane])
                        low = k;
                lifetime.windowStart = static_cast<f64>(low) * kPersistStep;
            }
        }
        // Another period than the window's: its mean over its own.
        const std::size_t lag =
            static_cast<std::size_t>(std::lround(lifetime.period / kPersistStep));
        for (std::size_t f = 0; lifetime.windowed && lag > 0 && f < fieldsSeen.size(); ++f) {
            if (periods[f] <= 0 || f == lead)
                continue;
            const std::size_t own = static_cast<std::size_t>(periods[f]);
            if (own == lag || (lag % own) == 0)
                continue;
            Lanes mean{};
            for (std::size_t k = kSettle; k < kSettle + own; ++k)
                for (std::size_t l = 0; l < 4; ++l)
                    mean[l] += series[f][0][k][l] / static_cast<f64>(own);
            char note[160];
            std::snprintf(note, sizeof(note),
                          "repeats every %.2f s, the particle's life every %.2f s: its mean",
                          static_cast<f64>(own) * kPersistStep, lifetime.period);
            persistMeans[fieldsSeen[f]] = {mean, note, widths[f]};
        }
    }

    // The life fractions a stream is read at: an even grid, every key of the
    // layer's curves, so a linear curve's corners are rows, and rows close to
    // either end, where a graded black key has no hue at exactly 0 but has one
    // just after it.
    std::vector<f64> at;
    {
        const u32 steps = std::max<u32>(2, options.lifeSteps);
        for (u32 k = 0; k < steps; ++k)
            at.push_back(static_cast<f64>(k) / (steps - 1));
        for (const f64 e : {1e-5, 1e-4, 1e-3}) {
            at.push_back(e);
            at.push_back(1.0 - e);
        }
        for (const corn_read::Sampler& sm : layer.samplers)
            if (sm.kind == corn_read::SamplerKind::Curve)
                for (const f32 t : sm.curve.times)
                    if (t > 0.0f && t < 1.0f)
                        at.push_back(t);
        std::sort(at.begin(), at.end());
        at.erase(std::unique(at.begin(), at.end(), [](f64 a, f64 b) { return b - a < 1e-7; }),
                 at.end());
    }
    // A windowed immortal particle stepped from the effect's start to the
    // window, once: every field's table starts from there.
    struct Warmed {
        Particle p;
        Rng rng{0};
        std::size_t steps = 0;
    };
    std::vector<Warmed> warmed;
    const auto warmUp = [&]() -> const std::vector<Warmed>& {
        if (!warmed.empty() || !evolve)
            return warmed;
        for (std::size_t i = 0; i < born.size(); ++i) {
            Warmed w{born[i], Rng(options.seed ^ (0xA5A5ull + i)), 0};
            for (; static_cast<f64>(w.steps) * kPersistStep < lifetime.windowStart - 1e-9;
                 ++w.steps) {
                Scene step = scene;
                step.dt = w.steps == 0 ? 0.0 : kPersistStep;
                step.time = step.effectAge = static_cast<f64>(w.steps) * kPersistStep;
                w.p.fields["self.lifeRatio"] = Scalar(0.0);
                evolve->Run(w.p.fields, step, w.rng);
            }
            warmed.push_back(std::move(w));
        }
        return warmed;
    };
    // Tabulate: per particle, each of @p fields at each life fraction of
    // @p grid, stepping evolve (when @p steps) with the particle's own dt.
    // Every row, even past an operation the evaluator does not run: it taints
    // only what reads it, which the depends below catch. A windowed immortal
    // particle: stepped from the effect's start to the window, then its age is
    // the window's start plus the life fraction times the period; its own life
    // ratio stays 0, as cornflakes has it.
    const bool windowed = lifetime.windowed;
    struct Tables {
        std::vector<std::vector<std::vector<Lanes>>> t; ///< [field][particle][row]
        std::vector<u8> width;
        std::vector<std::string> missing;
    };
    // With `clockFrom`, the births of `lateBorn`, that far into the effect.
    f64 clockFrom = 0.0;
    std::vector<Particle> lateBorn;
    const auto tabulateFields = [&](const std::vector<std::string>& fields,
                                    const std::vector<f64>& grid, bool steps) {
        Tables out{std::vector<std::vector<std::vector<Lanes>>>(
                       fields.size(), std::vector<std::vector<Lanes>>(
                                          born.size(), std::vector<Lanes>(grid.size()))),
                   std::vector<u8>(fields.size(), 1),
                   {}};
        for (std::size_t i = 0; i < born.size(); ++i) {
            const bool warms = windowed && steps;
            Particle p = warms ? warmUp()[i].p : clockFrom > 0.0 ? lateBorn[i] : born[i];
            const f64 life = windowed ? (lifetime.period > 0.0 ? lifetime.period : 1.0)
                                      : std::isfinite(p.life) ? p.life : 1.0;
            const f64 start = windowed ? lifetime.windowStart : 0.0;
            Rng rng = warms ? warmUp()[i].rng : Rng(options.seed ^ (0xA5A5ull + i));
            const std::size_t warm = warms ? warmUp()[i].steps : 0;
            for (std::size_t k = 0; k < grid.size(); ++k) {
                const f64 lr = grid[k];
                p.fields["self.lifeRatio"] = Scalar(windowed ? 0.0 : lr);
                Scene step = scene;
                step.dt =
                    k == 0 ? (warm > 0 ? kPersistStep : 0.0) : life * (grid[k] - grid[k - 1]);
                step.time = clockFrom + start + life * lr;
                step.effectAge = clockFrom + start + life * lr;
                if (steps) // at life 0 with dt 0: a stream evolve alone writes
                    if (!evolve->Run(p.fields, step, rng))
                        for (const std::string& u : evolve->Unsupported())
                            if (std::find(out.missing.begin(), out.missing.end(), u) ==
                                out.missing.end())
                                out.missing.push_back(u);
                for (std::size_t f = 0; f < fields.size(); ++f)
                    if (const auto it = p.fields.find(fields[f]); it != p.fields.end()) {
                        out.t[f][i][k] = it->second.v;
                        out.width[f] = std::max<u8>(out.width[f], it->second.width);
                    }
            }
        }
        return out;
    };
    // Every field on the common grid from one run: evolve leaves a field it
    // does not store as it was born, and runs only when it stores one.
    bool anyEvolves = false;
    for (const std::string& f : fieldsSeen)
        anyEvolves = anyEvolves || (evolve && evolve->program().StoreOf(f) >= 0);
    const Tables common = tabulateFields(fieldsSeen, at, anyEvolves);
    // A stream read off the clock, the camera, the emitter, the world or the
    // payload, held at its mean (`StreamReading::held`): births at effect
    // ages over a few seconds, which covers what cycles on the effect's age,
    // each over its life.
    const auto heldMean = [&](const std::string& field, bool steps) -> std::optional<Lanes> {
        constexpr f64 kSpan = 4.0;
        constexpr u32 kAges = 16, kRows = 32;
        const std::size_t births = std::min<std::size_t>(options.seeds, 16);
        Lanes sum{};
        f64 n = 0.0;
        for (u32 a = 0; a < kAges; ++a) {
            Scene from = scene;
            from.time = from.effectAge = kSpan * a / kAges;
            for (std::size_t i = 0; i < births; ++i) {
                Particle p;
                Birth(model, layer, init ? &*init : nullptr, birthRng(i), p, from, handed, i);
                const f64 life = std::isfinite(p.life) ? p.life : 1.0;
                Rng rng(options.seed ^ (0xA5A5ull + i));
                for (u32 k = 0; k <= kRows; ++k) {
                    const f64 lr = static_cast<f64>(k) / kRows;
                    p.fields["self.lifeRatio"] = Scalar(lr);
                    Scene step = from;
                    step.dt = k == 0 ? 0.0 : life / kRows;
                    step.time = step.effectAge = from.time + life * lr;
                    if (steps)
                        evolve->Run(p.fields, step, rng);
                    if (const auto it = p.fields.find(field); it != p.fields.end()) {
                        for (std::size_t l = 0; l < 4; ++l)
                            sum[l] += it->second.v[l];
                        n += 1.0;
                    }
                }
            }
        }
        if (n == 0.0)
            return std::nullopt;
        for (f64& x : sum)
            x /= n;
        return sum;
    };
    // A stream that reads the clock alone, tabulated with births at
    // @p from seconds into the effect.
    const auto tabulateFrom = [&](const std::string& field, bool steps, const std::vector<f64>& grid,
                                  f64 from) {
        clockFrom = from;
        if (from > 0.0) {
            lateBorn.assign(born.size(), Particle{});
            Scene at = scene;
            at.time = at.effectAge = from;
            for (u32 i = 0; i < lateBorn.size(); ++i)
                Birth(model, layer, init ? &*init : nullptr, birthRng(i), lateBorn[i], at, handed, i);
        }
        Tables one = tabulateFields({field}, grid, steps);
        return std::move(one.t[0]);
    };
    const auto same = [&](const std::vector<std::vector<Lanes>>& x,
                          const std::vector<std::vector<Lanes>>& y, u8 width) {
        f64 peak = 1e-12;
        for (const auto& row : x)
            for (const Lanes& v : row)
                for (std::size_t l = 0; l < width; ++l)
                    peak = std::max(peak, std::abs(v[l]));
        for (std::size_t i = 0; i < x.size() && i < y.size(); ++i)
            for (std::size_t k = 0; k < x[i].size() && k < y[i].size(); ++k)
                for (std::size_t l = 0; l < width; ++l)
                    if (std::abs(x[i][k][l] - y[i][k][l]) > 1e-4 * peak)
                        return false;
        return true;
    };
    for (const std::string& field : fieldsSeen) {
        clockFrom = 0.0;
        StreamReading s;
        s.field = field;
        const std::size_t fieldIndex = static_cast<std::size_t>(&field - fieldsSeen.data());
        const bool evolves = evolve && evolve->program().StoreOf(field) >= 0;
        std::vector<std::string> missing;
        const auto tabulate = [&](const std::vector<f64>& grid) {
            Tables one = tabulateFields({field}, grid, evolves);
            s.width = std::max(s.width, one.width[0]);
            for (const std::string& u : one.missing)
                if (std::find(missing.begin(), missing.end(), u) == missing.end())
                    missing.push_back(u);
            return std::move(one.t[0]);
        };
        if (const auto mean = persistMeans.find(field); mean != persistMeans.end()) {
            s.depends = deepDepends(field);
            s.form = Form::Constant;
            s.lo = s.hi = mean->second.mean;
            s.loss = mean->second.note;
            s.width = mean->second.width;
            out.streams.push_back(std::move(s));
            continue;
        }
        std::vector<f64> grid = at;
        std::vector<std::vector<Lanes>> table = common.t[fieldIndex];
        s.width = std::max(s.width, common.width[fieldIndex]);
        if (evolves)
            missing = common.missing;
        s.depends = deepDepends(field);
        // What it depends on first: a turbulence or spatial sample the
        // evaluator does not run reads the world either way.
        // A spatial query is dropped for the motion's fit (D§9.7) and nowhere
        // else: a stream that reads one reads the world. A windowed immortal
        // particle's clock is its age; with `emitterAtRest` the emitter's
        // frame is read at rest.
        u32 refused = kClock | kCamera | kEmitter | kWorld | kPayload | kSpatial;
        if (windowed)
            refused &= ~kClock;
        // A rider is handed its parent's elements as their means (`payload`),
        // any other layer the means of what its spawners hand.
        if ((options.riding && !options.payload.empty()) ||
            (!options.riding && !handed.means.empty())) {
            refused &= ~kPayload;
            if ((s.depends & kPayload) != 0 && !options.riding)
                out.handedMeans = true;
        }
        if (options.emitterAtRest && (s.depends & refused) == kEmitter) {
            refused &= ~kEmitter;
            s.atRest = true;
        }
        // The clock alone, where births late in the effect all draw it
        // alike (a ramp as the effect starts): read off those, and how soon
        // they settle.
        if ((s.depends & refused) == kClock && (s.depends & kUnsupported) == 0 && !windowed) {
            constexpr f64 kLate = 4.0;
            std::vector<std::vector<Lanes>> late = tabulateFrom(field, evolves, grid, kLate);
            bool settled = true;
            for (const f64 t : {2.0, 3.1})
                settled = settled && same(tabulateFrom(field, evolves, grid, t), late, 4);
            if (settled) {
                for (const f64 t : {0.0, 0.1, 0.25, 0.5, 1.0, 2.0})
                    if (t == 0.0 ? same(table, late, 4) : same(tabulateFrom(field, evolves, grid, t), late, 4)) {
                        s.settles = t;
                        break;
                    }
                tabulateFrom(field, evolves, grid, kLate);
                table = std::move(late);
                refused &= ~kClock;
            }
        }
        if ((s.depends & refused) != 0) {
            s.why = "depends on the clock, the camera, the emitter, the world or the payload";
            if ((s.depends & kUnsupported) == 0)
                s.held = heldMean(field, evolves);
            out.streams.push_back(std::move(s));
            continue;
        }
        if ((s.depends & kUnsupported) != 0) {
            s.why = "an operation this evaluator does not run";
            for (const std::string& u : missing)
                s.why += ": " + u;
            out.streams.push_back(std::move(s));
            continue;
        }
        // Constant?
        bool constant = true;
        for (const auto& row : table)
            for (const Lanes& v : row)
                constant = constant && Close(v, table[0][0], s.width, options.tolerance);
        if (constant) {
            s.form = Form::Constant;
            s.lo = s.hi = table[0][0];
            out.streams.push_back(std::move(s));
            continue;
        }
        // Fixed for life, affine in one draw?
        bool fixedForLife = true;
        for (const auto& row : table)
            for (const Lanes& v : row)
                fixedForLife = fixedForLife && Close(v, row[0], s.width, options.tolerance);
        if (fixedForLife) {
            std::vector<Lanes> births;
            for (const auto& row : table)
                births.push_back(row[0]);
            if (AffineInOne(births, s.width, 1e-4, s.lo, s.hi)) {
                s.form = Form::AffineRandom;
                for (std::size_t k = s.width; k < 4; ++k)
                    s.lo[k] = s.hi[k] = 0.0;
                std::size_t lead = 0;
                for (std::size_t k = 1; k < s.width; ++k)
                    if (std::abs(s.hi[k] - s.lo[k]) > std::abs(s.hi[lead] - s.lo[lead]))
                        lead = k;
                const f64 span = s.hi[lead] - s.lo[lead];
                for (std::size_t i = 0; i < options.seeds && span != 0.0; ++i)
                    s.draws.push_back((births[i][lead] - s.lo[lead]) / span);
                std::sort(s.draws.begin(), s.draws.end());
            } else {
                // Several draws (an HSV variation): each particle its own
                // value, kept as the sampled births' rows.
                s.form = Form::PerParticle;
                s.at = grid;
                for (std::size_t i = 0; i < options.seeds && i < table.size(); ++i)
                    s.rows.push_back(table[i]);
            }
            out.streams.push_back(std::move(s));
            continue;
        }
        // A particle that lives until it is killed has no life ratio to be a
        // curve of: what changes, changes with its age.
        if (!windowed && std::any_of(born.begin(), born.end(),
                                     [](const Particle& p) { return !std::isfinite(p.life); })) {
            s.why = "changes with age, and the particle lives until it is killed";
            out.streams.push_back(std::move(s));
            continue;
        }
        // Read between rows wherever the stream strays from the line through
        // them by more than 1% of its peak: a clamp's corner, or a hue coming
        // out of grey, falls between the even rows.
        for (u32 level = 0; level < 6; ++level) {
            std::vector<f64> fine;
            for (std::size_t k = 0; k + 1 < grid.size(); ++k) {
                fine.push_back(grid[k]);
                fine.push_back(0.5 * (grid[k] + grid[k + 1]));
            }
            fine.push_back(grid.back());
            const std::vector<std::vector<Lanes>> t = tabulate(fine);
            f64 peak = 1e-9;
            for (const auto& row : t)
                for (const Lanes& v : row)
                    for (std::size_t l = 0; l < s.width; ++l)
                        peak = std::max(peak, std::abs(v[l]));
            const std::size_t before = grid.size();
            for (std::size_t j = 1; j < fine.size(); j += 2) {
                bool strays = false;
                for (std::size_t i = 0; i < t.size() && !strays; ++i)
                    for (std::size_t l = 0; l < s.width && !strays; ++l)
                        strays = std::abs(t[i][j][l] - 0.5 * (t[i][j - 1][l] + t[i][j + 1][l])) >
                                 0.01 * peak;
                if (strays)
                    grid.push_back(fine[j]);
            }
            if (grid.size() == before)
                break;
            std::sort(grid.begin(), grid.end());
            table = tabulate(grid);
        }
        const std::size_t n = grid.size();
        // A function of life alone?
        bool lifeOnly = true;
        for (const auto& row : table)
            for (std::size_t k = 0; k < n; ++k)
                lifeOnly = lifeOnly && Close(row[k], table[0][k], s.width, options.tolerance);
        if (lifeOnly) {
            s.form = Form::LifeCurve;
            s.at = grid;
            s.table = table[0];
            out.streams.push_back(std::move(s));
            continue;
        }
        // A life curve times one draw: every row is the first row scaled.
        bool scaled = true;
        std::vector<f64> factors;
        for (const auto& row : table) {
            f64 f = 0.0;
            bool found = false;
            for (std::size_t k = 0; k < n && !found; ++k)
                for (std::size_t l = 0; l < s.width && !found; ++l)
                    if (std::abs(table[0][k][l]) > 1e-9) {
                        f = row[k][l] / table[0][k][l];
                        found = true;
                    }
            for (std::size_t k = 0; k < n && scaled; ++k) {
                Lanes p{};
                for (std::size_t l = 0; l < 4; ++l)
                    p[l] = table[0][k][l] * f;
                scaled = Close(row[k], p, s.width, 1e-4);
            }
            factors.push_back(f);
        }
        if (scaled && !factors.empty()) {
            const auto [mn, mx] = std::minmax_element(factors.begin(), factors.end());
            // Normalise the table to the middle factor.
            const f64 mid = 0.5 * (*mn + *mx);
            s.form = Form::LifeTimesRandom;
            s.lo = {*mn / mid, *mn / mid, *mn / mid, *mn / mid};
            s.hi = {*mx / mid, *mx / mid, *mx / mid, *mx / mid};
            for (std::size_t i = 0; i < options.seeds && *mx > *mn; ++i)
                s.draws.push_back((factors[i] - *mn) / (*mx - *mn));
            std::sort(s.draws.begin(), s.draws.end());
            s.at = grid;
            s.table = table[0];
            for (Lanes& v : s.table)
                for (f64& x : v)
                    x *= mid / (factors[0] != 0.0 ? factors[0] : 1.0);
            out.streams.push_back(std::move(s));
            continue;
        }
        // A line over life per particle, its start and its change drawn: a
        // spin at a rate of its own (D§9.3).
        {
            const f64 span = grid.back() - grid.front();
            bool lines = span > 0.0;
            s.lineRange = {1e300, -1e300, 1e300, -1e300};
            for (std::size_t i = 0; i < table.size() && lines; ++i) {
                const auto& row = table[i];
                for (std::size_t l = 0; l < s.width && lines; ++l) {
                    const f64 a = row.front()[l];
                    const f64 b = (row.back()[l] - a) / span;
                    for (std::size_t k = 0; k < n && lines; ++k) {
                        const f64 want = a + b * (grid[k] - grid.front());
                        lines = std::abs(row[k][l] - want) <=
                                1e-4 * std::max({1.0, std::abs(want), std::abs(b)});
                    }
                }
                const f64 start =
                    row.front()[0] - grid.front() * (row.back()[0] - row.front()[0]) / span;
                const f64 change = (row.back()[0] - row.front()[0]) / span;
                if (i < options.seeds)
                    s.lines.push_back({start, change});
                s.lineRange = {std::min(s.lineRange[0], start), std::max(s.lineRange[1], start),
                               std::min(s.lineRange[2], change), std::max(s.lineRange[3], change)};
            }
            if (lines) {
                s.form = Form::LinePerParticle;
                out.streams.push_back(std::move(s));
                continue;
            }
            s.lines.clear();
            s.lineRange = {};
        }
        // Each particle its own curve over life (an HSV variation, draws
        // times a curve): the sampled births' rows, for a fit of their own.
        s.form = Form::PerParticle;
        s.at = grid;
        for (std::size_t i = 0; i < options.seeds && i < table.size(); ++i)
            s.rows.push_back(table[i]);
        out.streams.push_back(std::move(s));
    }
    clockFrom = 0.0;

    // Motion. The state is the evolve-stored float3 fields that read
    // themselves: the velocity is the one whose step reads no other state
    // field, the position the one whose step reads the velocity. The drawn
    // position may be an offset of it (sentryward draws sInitPosition + l0).
    MotionReading& mo = out.motion;
    // What the drawn position moves by at birth, over a short step from
    // @p fields: a velocity no field need hold. The step ages the particle as
    // the runtime does, its life fraction too (F8: a rise on a curve over
    // life is part of its launch).
    const auto rateAtBirth = [&](const Fields& fields, const Scene& at, u64 seed,
                                 const std::string& drawn, std::array<f64, 3>& rate) {
        constexpr f64 h = 1e-4;
        std::array<std::array<f64, 3>, 2> p{};
        for (int j = 0; j < 2; ++j) {
            Fields f = fields;
            Rng rng(seed);
            Scene s = at;
            s.dt = j == 0 ? 0.0 : h;
            s.time = s.effectAge = s.dt;
            if (const auto inv = f.find("self.invLife"), ratio = f.find("self.lifeRatio");
                j == 1 && inv != f.end() && ratio != f.end() && std::isfinite(inv->second.v[0]))
                ratio->second = Scalar(ratio->second.v[0] + h * inv->second.v[0]);
            evolve->Run(f, s, rng);
            const auto it = f.find(drawn);
            if (it == f.end())
                return false;
            p[j] = {it->second.v[0], it->second.v[1], it->second.v[2]};
        }
        for (int k = 0; k < 3; ++k)
            rate[k] = (p[1][k] - p[0][k]) / h;
        return true;
    };
    // No field moves the position: its path, stepped at 30 Hz over each
    // sampled life as the runtime steps it, read as the law StarCraft II
    // integrates, a launch (the rate at birth) under a drag and an
    // acceleration all share. A line or a fall is exact. An orbit about the
    // emitter's z is read as a turn of the particle's own and the law in the
    // frame turning with it (F8, D§12.2); any other path is carried as the
    // nearest law with its error. A path read off a clock that is the age
    // (@p ageClock) crosses only within Rule A, as it did not before.
    const auto readPath = [&](const std::string& drawn, u32 positionBad, const auto& stepReads,
                              bool ageClock) {
        if (const u32 r = evolve->StoreDepends(drawn) & positionBad; r != 0) {
            mo.why = stepReads(r);
            return;
        }
        using V3 = std::array<f64, 3>;
        constexpr f64 dt = 1.0 / 30.0;
        struct Path {
            V3 u{};
            V3 p0{};
            std::vector<f64> t;
            std::vector<V3> y;
            f64 travel = 0.0;
        };
        // Birth @p p's path over its life from where it is born.
        const auto pathOf = [&](std::size_t p, Path& path) {
            if (!rateAtBirth(born[p].fields, scene, options.seed ^ p, drawn, path.u))
                return false;
            const f64 life = std::isfinite(born[p].life) ? born[p].life : 2.0;
            Fields f = born[p].fields;
            Rng rng(options.seed ^ p);
            Scene s = scene;
            s.dt = 0.0;
            s.time = s.effectAge = 0.0;
            f["self.lifeRatio"] = Scalar(0.0);
            evolve->Run(f, s, rng);
            V3& p0 = path.p0;
            if (const auto it = f.find(drawn); it != f.end())
                p0 = {it->second.v[0], it->second.v[1], it->second.v[2]};
            const u32 steps = std::clamp<u32>(static_cast<u32>(life / dt), 2u, 300u);
            for (u32 k = 1; k <= steps; ++k) {
                const f64 t = k * dt;
                s.dt = dt;
                s.time = s.effectAge = t;
                f["self.lifeRatio"] = Scalar(std::min(1.0, t / life));
                evolve->Run(f, s, rng);
                const auto it = f.find(drawn);
                if (it == f.end())
                    break;
                V3 y{};
                for (int a = 0; a < 3; ++a)
                    y[a] = it->second.v[a] - p0[a];
                path.t.push_back(t);
                path.y.push_back(y);
                path.travel =
                    std::max(path.travel, std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]));
            }
            return true;
        };
        std::vector<Path> paths;
        for (std::size_t p = 0; p < std::min<std::size_t>({born.size(), options.seeds, 16}); ++p) {
            Path path;
            if (!pathOf(p, path)) {
                mo.why = "no velocity field feeds the position";
                return;
            }
            paths.push_back(std::move(path));
        }
        // A path's turn about the emitter's z, radians a second: its
        // unwrapped angle's slope over its life, by least squares; 0 where it
        // passes near the axis, which no turn reads.
        const auto turnOf = [](const Path& path) {
            const f64 near = 1e-3 * (1.0 + path.travel);
            if (std::hypot(path.p0[0], path.p0[1]) < near || path.t.empty())
                return 0.0;
            f64 last = std::atan2(path.p0[1], path.p0[0]), angle = 0.0;
            f64 st = 0.0, sa = 0.0, stt = 0.0, sta = 0.0, n = 1.0;
            for (std::size_t i = 0; i < path.t.size(); ++i) {
                const f64 x = path.p0[0] + path.y[i][0], y = path.p0[1] + path.y[i][1];
                if (std::hypot(x, y) < near)
                    return 0.0;
                const f64 a = std::atan2(y, x);
                angle += std::remainder(a - last, kTwoPi);
                last = a;
                const f64 t = path.t[i];
                st += t;
                sa += angle;
                stt += t * t;
                sta += t * angle;
                n += 1.0;
            }
            const f64 den = n * stt - st * st;
            return den > 0.0 ? (n * sta - st * sa) / den : 0.0;
        };
        // At drag k: y = u·φ1(t) + g·φ2(t), g by least squares over every
        // path; the error is the worst point's over its path's travel.
        const auto fitAt = [](const std::vector<Path>& paths, f64 k, V3& g) {
            const auto phi1 = [k](f64 t) { return k > 0.0 ? (1.0 - std::exp(-k * t)) / k : t; };
            const auto phi2 = [&](f64 t) { return k > 0.0 ? (t - phi1(t)) / k : 0.5 * t * t; };
            for (int a = 0; a < 3; ++a) {
                f64 num = 0.0, den = 0.0;
                for (const Path& path : paths)
                    for (std::size_t i = 0; i < path.t.size(); ++i) {
                        const f64 b = phi2(path.t[i]);
                        num += (path.y[i][a] - path.u[a] * phi1(path.t[i])) * b;
                        den += b * b;
                    }
                g[a] = den > 0.0 ? num / den : 0.0;
            }
            f64 error = 0.0;
            for (const Path& path : paths)
                for (std::size_t i = 0; i < path.t.size(); ++i) {
                    f64 r2 = 0.0;
                    for (int a = 0; a < 3; ++a) {
                        const f64 r =
                            path.y[i][a] - path.u[a] * phi1(path.t[i]) - g[a] * phi2(path.t[i]);
                        r2 += r * r;
                    }
                    error = std::max(error, std::sqrt(r2) / std::max(path.travel, 1e-4));
                }
            return error;
        };
        const auto lawOf = [&](const std::vector<Path>& paths, f64& drag, V3& g) {
            drag = 0.0;
            f64 error = fitAt(paths, 0.0, g);
            if (error <= 1e-3)
                return error;
            // A drag from a twentieth to a few hundred a second, then the
            // bracket about the best refined.
            f64 best = error, at = 0.0;
            for (f64 k = 0.05; k < 500.0; k *= 1.3) {
                V3 gk{};
                if (const f64 e = fitAt(paths, k, gk); e < best) {
                    best = e;
                    at = k;
                }
            }
            if (at > 0.0) {
                f64 lo = at / 1.3, hi = at * 1.3;
                for (int i = 0; i < 30; ++i) {
                    const f64 a = lo + (hi - lo) * 0.382, b = lo + (hi - lo) * 0.618;
                    V3 ga{}, gb{};
                    if (fitAt(paths, a, ga) < fitAt(paths, b, gb))
                        hi = b;
                    else
                        lo = a;
                }
                drag = 0.5 * (lo + hi);
                error = fitAt(paths, drag, g);
                if (error > best) {
                    drag = at;
                    error = fitAt(paths, drag, g);
                }
            }
            return error;
        };
        V3 g{};
        f64 drag = 0.0;
        f64 error = lawOf(paths, drag, g);
        // An orbit: each path seen from a frame turning at its own speed,
        // which a bone spinning so carries, the law read on what is left. It
        // stands where most paths turn a twelfth of a turn or more over their
        // lives and the law then misses by half as much or less; past Rule A
        // it is carried as any path is (a rise that eases in and out).
        bool orbit = false;
        f64 orbitError = std::numeric_limits<f64>::infinity();
        if (error > 1e-3 && !paths.empty()) {
            std::vector<f64> turns, swept;
            for (const Path& path : paths) {
                turns.push_back(turnOf(path));
                swept.push_back(std::abs(turns.back()) * (path.t.empty() ? 0.0 : path.t.back()));
            }
            std::vector<f64> sorted = swept;
            std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
            if (sorted[sorted.size() / 2] >= kTwoPi / 12.0) {
                std::vector<Path> turned = paths;
                for (std::size_t i = 0; i < turned.size(); ++i) {
                    Path& path = turned[i];
                    const f64 w = turns[i];
                    const V3 p0 = path.p0;
                    path.u = {path.u[0] + w * p0[1], path.u[1] - w * p0[0], path.u[2]};
                    for (std::size_t k = 0; k < path.t.size(); ++k) {
                        const f64 c = std::cos(w * path.t[k]), s = std::sin(w * path.t[k]);
                        const f64 x = p0[0] + path.y[k][0], y = p0[1] + path.y[k][1];
                        path.y[k][0] = c * x + s * y - p0[0];
                        path.y[k][1] = -s * x + c * y - p0[1];
                    }
                }
                f64 turnedDrag = 0.0;
                V3 turnedG{};
                const f64 e = lawOf(turned, turnedDrag, turnedG);
                orbitError = e;
                if (std::isfinite(e) && e <= 0.5 * error) {
                    orbit = true;
                    error = e;
                    drag = turnedDrag;
                    g = turnedG;
                }
            }
        }
        if (!std::isfinite(error) || paths.empty()) {
            mo.why = "no velocity field feeds the position, and its path cannot be read";
            return;
        }
        if (ageClock && !orbit && error > 0.1) {
            char line[200];
            char tried[48] = "";
            if (std::isfinite(orbitError))
                std::snprintf(tried, sizeof tried, "; as an orbit, %.3f", orbitError);
            std::snprintf(line, sizeof line,
                          "the step reads the clock as the particle's age, and its path is no law "
                          "within Rule A (off by %.3f of its travel%s)",
                          error, tried);
            mo.why = line;
            return;
        }
        if (orbit) {
            // Every birth's speed, the corners' too.
            mo.orbits.assign(born.size(), 0.0);
            for (std::size_t p = 0; p < born.size(); ++p) {
                Path path;
                if (pathOf(p, path))
                    mo.orbits[p] = turnOf(path);
            }
        }
        mo.pathRead = true;
        mo.pathError = error;
        mo.drag = drag;
        mo.gravity = g;
        mo.exact = true;
        mo.constantVelocity =
            drag == 0.0 && std::abs(g[0]) + std::abs(g[1]) + std::abs(g[2]) < 1e-9;
        mo.classified = true;
    };
    const auto readMotion = [&]() {
        std::string drawn = options.position;
        for (const corn_read::Renderer& r : layer.renderers)
            for (const corn_read::RendererInput& in : r.inputs)
                if (drawn.empty() && in.semantic == 0 && in.additional.empty())
                    drawn = in.field;
        mo.position = drawn;
        if (drawn.empty()) {
            mo.why = "no position input";
            return;
        }
        // A step that casts rays at the scene collides (P3.6).
        const auto stepReads = [&](u32 r) {
            std::string named;
            for (const corn_read::DagNode& n : evolve->program().nodes) {
                if ((r & kWorld) != 0 && n.name.rfind("scene.intersect", 0) == 0)
                    return std::string("the step collides with the scene (P3.6)");
                if (const corn_read::Sampler* t = layer.FindSampler(n.object);
                    (r & kWorld) != 0 && t != nullptr &&
                    t->kind == corn_read::SamplerKind::Turbulence)
                    return std::string("the step is turbulent (P2.7)");
                if (named.empty() && n.op == corn_read::NodeOp::Call &&
                    (evolve->DependsOn(n.id) & (kWorld | kUnsupported)) != 0)
                    named = (n.object.empty() ? "" : n.object + ".") + n.name;
            }
            return "the step reads " + ReadsWhat(r) + (named.empty() ? "" : ": " + named);
        };
        // What a step may not read: the camera only where the nudge is dropped;
        // in a calm scene the world, whose collision and turbulence it names.
        u32 bad = kUnsupported | kWorld | kClock | kCamera | kPayload;
        if (options.calm && evolve) {
            mo.calmed = Calmed(layer);
            if (!mo.calmed.empty())
                bad &= ~kWorld;
        }
        const u32 positionBad = mo.nudged ? bad & ~kCamera : bad;
        // A position that reads the clock only as the particle's own age (its
        // birth's time kept at init, `scene.time − sBirthTime`): born later and
        // stepped from then, it takes the same path (F8).
        const auto clockIsAge = [&](const std::string& drawn) {
            if (!evolve || (evolve->StoreDepends(drawn) & positionBad) != kClock)
                return false;
            constexpr f64 kLater = 7.25;
            for (std::size_t i = 0; i < std::min<std::size_t>(born.size(), 4); ++i) {
                Scene later = scene;
                later.time = later.effectAge = kLater;
                Particle q;
                Birth(model, layer, init ? &*init : nullptr, birthRng(i), q, later, handed, i);
                Fields a = born[i].fields, b = q.fields;
                Rng ra(options.seed ^ i), rb(options.seed ^ i);
                const f64 life = std::isfinite(born[i].life) ? born[i].life : 2.0;
                for (int k = 0; k <= 4; ++k) {
                    Scene sa = scene, sb = scene;
                    sa.dt = sb.dt = k == 0 ? 0.0 : 0.25 * life;
                    sa.time = sa.effectAge = 0.25 * life * k;
                    sb.time = sb.effectAge = kLater + 0.25 * life * k;
                    a["self.lifeRatio"] = b["self.lifeRatio"] = Scalar(0.25 * k);
                    evolve->Run(a, sa, ra);
                    evolve->Run(b, sb, rb);
                    const auto x = a.find(drawn), y = b.find(drawn);
                    if (x == a.end() || y == b.end())
                        return false;
                    // Within the rounding a later clock costs in floats.
                    for (int c = 0; c < 3; ++c)
                        if (std::abs(x->second.v[c] - y->second.v[c]) >
                            1e-3 * (1.0 + std::abs(x->second.v[c])))
                            return false;
                }
            }
            return true;
        };
        if (!evolve || evolve->program().StoreOf(drawn) < 0) {
            mo.classified = true;
            mo.constantVelocity = true;
            mo.why = "the position does not move";
            return;
        }
        {
            // A position that no step moves: still where it was born, against
            // the emitter, over a quarter and a half of its life. It needs no
            // velocity, whatever state the step keeps (a zero velocity folds
            // away, leaving the offset it would have moved as the only state).
            bool still = true;
            for (std::size_t p = 0; p < std::min<std::size_t>(born.size(), 8) && still; ++p) {
                Fields f = born[p].fields;
                Rng rng(options.seed ^ p);
                const f64 life = std::isfinite(born[p].life) ? born[p].life : 1.0;
                std::array<f64, 3> first{};
                for (int step = 0; step < 3 && still; ++step) {
                    Scene s = scene;
                    s.dt = step == 0 ? 0.0 : 0.25 * life;
                    s.time = s.effectAge = 0.25 * life * step;
                    f["self.lifeRatio"] = Scalar(0.25 * step);
                    evolve->Run(f, s, rng);
                    const auto it = f.find(drawn);
                    if (it == f.end()) {
                        still = false;
                        break;
                    }
                    for (int k = 0; k < 3; ++k) {
                        if (step == 0)
                            first[k] = it->second.v[k];
                        else
                            still = still && std::abs(it->second.v[k] - first[k]) <=
                                                 1e-6 * (1.0 + std::abs(first[k]));
                    }
                }
            }
            if (still) {
                mo.constantVelocity = true;
                mo.why = "the position does not move";
                mo.classified = true;
                return;
            }
        }
        const auto isState = [&](const std::string& f) {
            const auto it = born[0].fields.find(f);
            const bool vec3 =
                it == born[0].fields.end() || (it->second.width == 3 && !it->second.integral);
            if (!vec3 || evolve->program().StoreOf(f) < 0)
                return false;
            const std::vector<std::string> reads = evolve->StoreReads(f);
            return std::find(reads.begin(), reads.end(), f) != reads.end();
        };
        std::vector<std::string> state;
        for (const corn_read::Stmt& st : evolve->program().stmts)
            if (st.op == corn_read::StmtOp::Store &&
                std::find(state.begin(), state.end(), st.target) == state.end() &&
                isState(st.target))
                state.push_back(st.target);
        // The velocity is what the position moves by: over a short step,
        // (P(h) − P(0)) / h against each vector field of the particle. A
        // constant one the step never stores (no drag, no acceleration: it
        // folds away) is found so as well as a state.
        {
            constexpr f64 h = 1e-4;
            const auto positionAfter = [&](std::size_t p, f64 dt, std::array<f64, 3>& out) {
                Fields f = born[p].fields;
                Rng rng(options.seed ^ p);
                Scene step = scene;
                step.dt = dt;
                step.time = step.effectAge = dt;
                evolve->Run(f, step, rng);
                const auto it = f.find(drawn);
                if (it == f.end())
                    return false;
                out = {it->second.v[0], it->second.v[1], it->second.v[2]};
                return true;
            };
            std::vector<std::string> matches;
            for (const auto& [name, value] : born[0].fields)
                if (value.width == 3 && !value.integral && name != drawn)
                    matches.push_back(name);
            for (std::size_t p = 0; p < std::min<std::size_t>(born.size(), 4); ++p) {
                std::array<f64, 3> p0{}, p1{};
                if (!positionAfter(p, 0.0, p0) || !positionAfter(p, h, p1)) {
                    matches.clear();
                    break;
                }
                std::erase_if(matches, [&](const std::string& name) {
                    const auto it = born[p].fields.find(name);
                    if (it == born[p].fields.end())
                        return true;
                    for (int k = 0; k < 3; ++k) {
                        const f64 u = (p1[k] - p0[k]) / h;
                        const f64 v = it->second.v[k];
                        if (std::abs(u - v) > 1e-3 * std::max({1.0, std::abs(u), std::abs(v)}))
                            return true;
                    }
                    return false;
                });
            }
            // A state that reads no other state first (an offset drawn by the
            // same call as the velocity equals it at birth, and reads it),
            // then any state, then a constant; by name, for a stable pick.
            std::sort(matches.begin(), matches.end());
            const auto readsOtherState = [&](const std::string& f) {
                const std::vector<std::string> reads = evolve->StoreReads(f);
                for (const std::string& g : state)
                    if (g != f && std::find(reads.begin(), reads.end(), g) != reads.end())
                        return true;
                return false;
            };
            for (const std::string& m : matches)
                if (mo.velocity.empty() && evolve->program().StoreOf(m) >= 0 && !readsOtherState(m))
                    mo.velocity = m;
            for (const std::string& m : matches)
                if (mo.velocity.empty() && evolve->program().StoreOf(m) >= 0)
                    mo.velocity = m;
            if (mo.velocity.empty() && !matches.empty()) {
                mo.velocity = matches.front();
                if (const u32 r = evolve->StoreDepends(drawn) & positionBad; r != 0) {
                    mo.why = stepReads(r);
                    return;
                }
                // Moved by a constant: no drag and no acceleration.
                mo.constantVelocity = true;
                mo.classified = true;
                return;
            }
        }
        // A state the position reads without moving by it (a shape offset a
        // constant steps: the headhunter's whisps) is no velocity: the rate
        // must follow it.
        const auto feedsRate = [&](const std::string& f) {
            for (std::size_t p = 0; p < std::min<std::size_t>(born.size(), 4); ++p) {
                const auto it = born[p].fields.find(f);
                if (it == born[p].fields.end())
                    return false;
                Fields moved = born[p].fields;
                for (int k = 0; k < 3; ++k)
                    moved[f].v[k] += std::array<f64, 3>{0.37, -0.61, 0.83}[k];
                std::array<f64, 3> u0{}, u1{};
                if (!rateAtBirth(born[p].fields, scene, options.seed ^ p, drawn, u0) ||
                    !rateAtBirth(moved, scene, options.seed ^ p, drawn, u1))
                    return false;
                for (int k = 0; k < 3; ++k)
                    if (std::abs(u1[k] - u0[k]) > 1e-6 * (1.0 + std::abs(u0[k])))
                        return true;
            }
            return false;
        };
        for (const std::string& f : state) {
            const std::vector<std::string> reads = evolve->StoreReads(f);
            bool readsOther = false;
            for (const std::string& g : state)
                readsOther = readsOther ||
                             (g != f && std::find(reads.begin(), reads.end(), g) != reads.end());
            if (!readsOther && mo.velocity.empty() && feedsRate(f))
                mo.velocity = f;
        }
        if (mo.velocity.empty()) {
            const bool ageClock = clockIsAge(drawn);
            readPath(drawn, ageClock ? positionBad & ~kClock : positionBad, stepReads, ageClock);
            return;
        }
        if (const u32 r = (evolve->StoreDepends(mo.velocity) & bad) |
                          (evolve->StoreDepends(drawn) & positionBad);
            r != 0) {
            mo.why = stepReads(r);
            return;
        }
        // Probe v' = A·v + b on real particles: nothing but v is overridden, so a
        // wind that is the birth velocity stays itself (trap 7).
        const f64 dt = 1.0 / 30.0;
        const std::array<std::array<f64, 3>, 4> probes{
            {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
        Rng rng(options.seed);
        // One particle's step: its drag and the acceleration it settles to.
        const auto stepOf = [&](std::size_t p, f64& drag, std::array<f64, 3>& g, bool& exact) {
            std::array<std::array<f64, 3>, 4> next{};
            for (std::size_t j = 0; j < probes.size(); ++j) {
                Fields f = born[p].fields;
                f["self.lifeRatio"] = Scalar(0.25);
                Value v;
                v.width = 3;
                for (int k = 0; k < 3; ++k)
                    v.v[k] = probes[j][k];
                f[mo.velocity] = v;
                Scene step = scene;
                step.dt = dt;
                evolve->Run(f, step, rng);
                const auto it = f.find(mo.velocity);
                if (it == f.end()) {
                    mo.why = "the step does not store the velocity";
                    return false;
                }
                for (int k = 0; k < 3; ++k)
                    next[j][k] = it->second.v[k];
            }
            const std::array<f64, 3> b = next[0];
            const f64 a = next[1][0] - b[0];
            for (int k = 0; k < 3; ++k)
                for (int j = 0; j < 3; ++j)
                    if (std::abs((next[1 + j][k] - b[k]) - (k == j ? a : 0.0)) > 1e-6) {
                        mo.why = "the velocity step is not a scalar damping";
                        return false;
                    }
            drag = 0.0;
            g = {};
            exact = true;
            if (std::abs(a - 1.0) < 1e-9) {
                for (int k = 0; k < 3; ++k)
                    g[k] = b[k] / dt;
            } else {
                exact = a > 0.0;
                drag = exact ? -std::log(a) / dt : (1.0 - a) / dt;
                // Settles to v∞ = b / (1 − A); the effective acceleration is k·v∞.
                for (int k = 0; k < 3; ++k)
                    g[k] = drag * b[k] / (1.0 - a);
            }
            return true;
        };
        bool settlesAtBirth = true;
        bool sameGravity = true;
        for (std::size_t p = 0; p < std::min<std::size_t>(born.size(), 8); ++p) {
            f64 drag = 0.0;
            std::array<f64, 3> g{};
            bool exact = true;
            if (!stepOf(p, drag, g, exact))
                return;
            // Does the particle start where it settles? Then it never changes speed.
            const auto vit = born[p].fields.find(mo.velocity);
            const std::array<f64, 3> v0 =
                vit != born[p].fields.end()
                    ? std::array<f64, 3>{vit->second.v[0], vit->second.v[1], vit->second.v[2]}
                    : std::array<f64, 3>{0, 0, 0};
            for (int k = 0; k < 3; ++k) {
                const f64 vInf = drag > 0.0 ? g[k] / drag : std::numeric_limits<f64>::quiet_NaN();
                if (drag == 0.0 ? std::abs(g[k]) > 1e-9
                                : std::abs(vInf - v0[k]) > 1e-6 * std::max(1.0, std::abs(v0[k])))
                    settlesAtBirth = false;
            }
            if (p == 0) {
                mo.drag = drag;
                mo.gravity = g;
                mo.exact = exact;
            } else {
                sameGravity = sameGravity && std::abs(drag - mo.drag) < 1e-6;
                for (int k = 0; k < 3; ++k)
                    sameGravity = sameGravity && std::abs(g[k] - mo.gravity[k]) <
                                                     1e-6 * std::max(1.0, std::abs(g[k]));
            }
        }
        mo.constantVelocity = settlesAtBirth;
        if (!sameGravity && !settlesAtBirth) {
            // Each sampled birth's own: the fit reads them as a random mass
            // (D§9.2), or says why not.
            for (std::size_t p = 0; p < std::min<std::size_t>(born.size(), options.seeds); ++p) {
                f64 drag = 0.0;
                std::array<f64, 3> g{};
                bool exact = true;
                if (!stepOf(p, drag, g, exact))
                    return;
                mo.drags.push_back(drag);
                mo.accelerations.push_back(g);
            }
            f64 mean = 0.0;
            for (const f64 k : mo.drags)
                mean += k / static_cast<f64>(mo.drags.size());
            mo.drag = mean;
        }
        mo.classified = true;
    };
    readMotion();

    // The bounce (P3.6): a particle stepped into a ground plane halfway down
    // its free step, against the free step itself; hits on one particle, its
    // other fields kept (a bounce counter), until one kills it.
    const auto readCollision = [&]() {
        MotionReading::Collision& co = mo.collision;
        if (!options.calm || !evolve || !mo.classified || born.empty())
            return;
        for (const corn_read::DagNode& n : evolve->program().nodes)
            co.collides = co.collides || n.name.rfind("scene.intersect", 0) == 0;
        if (!co.collides)
            return;
        if (mo.velocity.empty()) {
            co.why = "the position moves by no velocity";
            return;
        }
        using V3 = std::array<f64, 3>;
        Rng rng(options.seed);
        // One step at velocity v: the velocity and the drawn position after.
        const auto step = [&](Fields& f, const V3& v, std::optional<f64> ground, V3& vOut,
                              V3& pOut) {
            f["self.lifeRatio"] = Scalar(0.25);
            Value vv;
            vv.width = 3;
            for (int k = 0; k < 3; ++k)
                vv.v[k] = v[k];
            f[mo.velocity] = vv;
            Scene s = scene;
            s.dt = 1.0 / 30.0;
            s.ground = ground;
            evolve->Run(f, s, rng);
            const auto vi = f.find(mo.velocity);
            const auto pi = f.find(mo.position);
            if (vi == f.end() || pi == f.end())
                return false;
            for (int k = 0; k < 3; ++k) {
                vOut[k] = vi->second.v[k];
                pOut[k] = pi->second.v[k];
            }
            return true;
        };
        // From f, the free step and the hit on a plane halfway down its first
        // ray (the drawn position may be an offset of where it starts); the
        // hit's kill.
        const auto hit = [&](Fields& f, const V3& v, V3& free, V3& bounced, bool& killed) {
            Fields fall = f;
            V3 at{};
            if (!step(fall, v, std::nullopt, free, at) || evolve->Killed() || evolve->Rays().empty())
                return false;
            const Evaluator::Ray ray = evolve->Rays().front();
            if (!(ray.to[2] < ray.from[2]))
                return false;
            const bool ok = step(f, v, 0.5 * (ray.from[2] + ray.to[2]), bounced, at);
            killed = evolve->Killed();
            return ok;
        };
        // Into the ground and along it, at two speeds.
        constexpr std::array<V3, 2> kInto{{{3.0, 1.0, -6.0}, {-1.0, 2.0, -12.0}}};
        bool first = true;
        for (std::size_t p = 0; p < std::min<std::size_t>(born.size(), 4); ++p)
            for (const V3& v : kInto) {
                Fields f = born[p].fields;
                V3 free{}, bounced{};
                bool killed = false;
                if (!hit(f, v, free, bounced, killed)) {
                    co.why = "its step casts no ray down";
                    return;
                }
                // A hit that kills has no bounce to read.
                if (killed)
                    continue;
                const f64 along = free[0] * free[0] + free[1] * free[1];
                const f64 friction = (bounced[0] * free[0] + bounced[1] * free[1]) / along;
                const f64 restitution = -bounced[2] / free[2];
                const f64 off = std::hypot(bounced[0] - friction * free[0],
                                           bounced[1] - friction * free[1]);
                if (std::abs(restitution + 1.0) < 1e-9 && std::abs(friction - 1.0) < 1e-9) {
                    co.why = "its hit leaves the velocity as it was";
                    return;
                }
                if (off > 1e-6 * std::sqrt(along) || restitution < 0.0 || friction < 0.0) {
                    co.why = "its hit is not a bounce";
                    return;
                }
                if (first) {
                    co.restitution = restitution;
                    co.friction = friction;
                    first = false;
                } else if (std::abs(restitution - co.restitution) > 1e-4 ||
                           std::abs(friction - co.friction) > 1e-4) {
                    co.why = "its bounce differs between particles or speeds";
                    return;
                }
            }
        Fields f = born[0].fields;
        for (u32 i = 1; i <= 64 && co.dieOn == 0; ++i) {
            V3 free{}, bounced{};
            bool killed = false;
            if (!hit(f, kInto[0], free, bounced, killed))
                break;
            if (killed)
                co.dieOn = i;
        }
        co.read = true;
        if (mo.calmed.find("turbulence") != std::string::npos)
            mo.calmed = "its turbulence (P2.7)";
        else
            mo.calmed.clear();
    };
    readCollision();

    // The turbulence's drift (P2.7): what the field adds to the drawn
    // position, each birth stepped at 30 Hz with the field and without it
    // (the field's time is the effect's age, so births spread over 2 s).
    const auto readDrift = [&]() {
        MotionReading::Drift& dr = mo.drift;
        if (!options.calm || !evolve || !mo.classified || mo.position.empty() ||
            mo.calmed.find("turbulence") == std::string::npos)
            return;
        if (!out.lifetime.classified || out.lifetime.infinite) {
            dr.why = "it lives until killed";
            return;
        }
        constexpr u32 kRows = 32, kBirths = 64;
        constexpr f64 kSpan = 2.0, kHz = 30.0;
        const std::size_t n = std::min<std::size_t>(kBirths, options.seeds);
        std::vector<std::array<std::array<f64, 3>, kRows + 1>> drift(n);
        std::vector<f64> lives(n, 1.0);
        for (std::size_t i = 0; i < n; ++i) {
            Scene from = scene;
            from.time = from.effectAge = kSpan * static_cast<f64>(i) / static_cast<f64>(n);
            Particle p;
            Birth(model, layer, init ? &*init : nullptr, birthRng(i), p, from, handed, i);
            const f64 life = std::isfinite(p.life) && p.life > 0.0 ? p.life : 1.0;
            lives[i] = life;
            const u32 sub = std::max<u32>(1, static_cast<u32>(std::lround(life * kHz / kRows)));
            Fields calm = p.fields, moved = p.fields;
            Rng rc(options.seed ^ (0xD71Full + i)), rm = rc;
            for (u32 k = 0; k <= kRows; ++k)
                for (u32 s = k == 0 ? sub - 1 : 0; s < sub; ++s) {
                    const f64 lr = (static_cast<f64>(k) - 1.0 + (s + 1.0) / sub) / kRows;
                    Scene step = from;
                    step.dt = k == 0 ? 0.0 : life / (kRows * sub);
                    step.time = step.effectAge = from.time + life * std::max(lr, 0.0);
                    calm["self.lifeRatio"] = moved["self.lifeRatio"] = Scalar(std::max(lr, 0.0));
                    evolve->Run(calm, step, rc);
                    step.turbulence = true;
                    evolve->Run(moved, step, rm);
                    if (s + 1 != sub)
                        continue;
                    const auto a = calm.find(mo.position), b = moved.find(mo.position);
                    if (a == calm.end() || b == moved.end()) {
                        dr.why = "its position is not stored";
                        return;
                    }
                    for (int c = 0; c < 3; ++c)
                        drift[i][k][c] = b->second.v[c] - a->second.v[c];
                }
        }
        dr.at.resize(kRows + 1);
        dr.rms.assign(kRows + 1, 0.0);
        dr.rate.assign(kRows + 1, 0.0);
        for (u32 k = 0; k <= kRows; ++k) {
            dr.at[k] = static_cast<f64>(k) / kRows;
            for (std::size_t i = 0; i < n; ++i)
                for (int c = 0; c < 3; ++c) {
                    dr.rms[k] += drift[i][k][c] * drift[i][k][c] / static_cast<f64>(n);
                    if (k > 0) {
                        const f64 v = (drift[i][k][c] - drift[i][k - 1][c]) * kRows / lives[i];
                        dr.rate[k] += v * v / static_cast<f64>(n);
                    }
                }
            dr.rms[k] = std::sqrt(dr.rms[k]);
            dr.rate[k] = std::sqrt(dr.rate[k]);
        }
        dr.rate[0] = dr.rate.size() > 1 ? dr.rate[1] : 0.0;
        // Two births' mean correlation: (|Σd|² − Σ|d|²) over (n − 1)·Σ|d|².
        std::array<f64, 3> sum{};
        f64 squares = 0.0;
        for (std::size_t i = 0; i < n; ++i)
            for (int c = 0; c < 3; ++c) {
                sum[c] += drift[i][kRows][c];
                squares += drift[i][kRows][c] * drift[i][kRows][c];
            }
        if (n > 1 && squares > 0.0)
            dr.correlation = (sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2] - squares) /
                             (static_cast<f64>(n - 1) * squares);
    };
    readDrift();

    // A vector stream against the velocity state, row by row (P1.13): on v's
    // direction, its length one multiple of |v|, a constant, or a multiple of
    // a scalar stream (the size), with or without |v|. A row where both are
    // zero says nothing; a still particle with an axis is none of them.
    if (!mo.velocity.empty())
        for (StreamReading& s : out.streams) {
            if (s.width != 3 || s.field == mo.velocity || s.field == mo.position ||
                (s.depends & kUnsupported) != 0)
                continue;
            struct By {
                std::string field;
                bool plain = true, speed = true;
                f64 c0 = 0.0, s0 = 0.0;
            };
            std::vector<By> bys;
            for (const StreamReading& g : out.streams)
                if (g.width == 1 && g.field != s.field)
                    bys.push_back({g.field});
            bool scale = true, length = true, seen = false, along = true;
            f64 k0 = 0.0, l0 = 0.0;
            std::vector<std::array<f64, 3>> rows;
            const auto any = [&] {
                bool b = scale || length || along;
                for (const By& y : bys)
                    b = b || y.plain || y.speed;
                return b;
            };
            for (std::size_t i = 0; i < born.size() && any(); ++i) {
                Particle p = born[i];
                const f64 life = std::isfinite(p.life) ? p.life : 1.0;
                Rng rng(options.seed ^ (0xA5A5ull + i));
                const auto none = [&] {
                    scale = length = along = false;
                    for (By& y : bys)
                        y.plain = y.speed = false;
                };
                const auto same = [](f64 a, f64 b) {
                    return std::abs(a - b) <= 1e-4 * std::max(std::abs(a), std::abs(b));
                };
                for (std::size_t k = 0; k < at.size() && any(); ++k) {
                    p.fields["self.lifeRatio"] = Scalar(at[k]);
                    Scene step = scene;
                    step.dt = k == 0 ? 0.0 : life * (at[k] - at[k - 1]);
                    step.time = step.effectAge = life * at[k];
                    if (evolve)
                        evolve->Run(p.fields, step, rng);
                    const auto a = p.fields.find(s.field);
                    const auto v = p.fields.find(mo.velocity);
                    if (a == p.fields.end() || v == p.fields.end()) {
                        none();
                        break;
                    }
                    const Lanes& x = a->second.v;
                    const Lanes& w = v->second.v;
                    const f64 vv = w[0] * w[0] + w[1] * w[1] + w[2] * w[2];
                    const f64 aa = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
                    if (vv < 1e-12) {
                        if (aa > 1e-9)
                            none();
                        continue;
                    }
                    const f64 kk = (x[0] * w[0] + x[1] * w[1] + x[2] * w[2]) / vv;
                    f64 off = 0.0;
                    for (int c = 0; c < 3; ++c)
                        off += (x[c] - kk * w[c]) * (x[c] - kk * w[c]);
                    if (std::sqrt(off) > 1e-4 * std::max(aa, 1e-6)) {
                        none();
                        break;
                    }
                    // The signed length: negative behind the velocity.
                    const f64 signedLength = kk < 0.0 ? -aa : aa;
                    const f64 speed = std::sqrt(vv);
                    if (!seen) {
                        k0 = kk;
                        l0 = signedLength;
                    }
                    scale = scale && same(kk, k0);
                    length = length && same(signedLength, l0);
                    for (By& y : bys) {
                        const auto g = p.fields.find(y.field);
                        const f64 gv = g == p.fields.end() ? 0.0 : g->second.v[0];
                        if (std::abs(gv) < 1e-12) {
                            if (aa > 1e-9)
                                y.plain = y.speed = false;
                            continue;
                        }
                        const f64 c = signedLength / gv, cs = c / speed;
                        if (!seen) {
                            y.c0 = c;
                            y.s0 = cs;
                        }
                        y.plain = y.plain && same(c, y.c0);
                        y.speed = y.speed && same(cs, y.s0);
                    }
                    if (i < options.seeds)
                        rows.push_back({at[k], kk, speed});
                    seen = true;
                }
            }
            if (!seen)
                continue;
            if (scale && k0 != 0.0) {
                s.alongScale = k0;
            } else if (length && l0 != 0.0) {
                s.alongLength = l0;
            } else {
                for (const By& y : bys)
                    if ((y.plain && y.c0 != 0.0) || (y.speed && y.s0 != 0.0)) {
                        s.alongBy = y.field;
                        s.alongBySpeed = !y.plain;
                        s.alongScale = y.plain ? y.c0 : y.s0;
                        break;
                    }
                if (s.alongBy.empty() && along)
                    s.alongRows = std::move(rows);
            }
        }

    // An axial quad's centre against the point the velocity moves (D§10.4):
    // the drawn position is that point plus c times the axis. At dt 0 the
    // step moves nothing by the velocity, so a nudge of the velocity moves
    // the drawn position by c times what it moves the axis, at every life
    // fraction. Its `ahead` is c along v; near −½ the quad trails the point
    // (the Ascended Light's rays start at their emitter), and the motion is
    // read at the point when every billboard draws such a quad.
    if (!mo.velocity.empty() && !mo.pathRead && evolve) {
        using V3 = std::array<f64, 3>;
        const auto dot = [](const V3& a, const V3& b) {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        };
        const auto offsetOf = [&](const std::string& position, const std::string& axis, f64& c,
                                  f64& sign) {
            bool seen = false;
            sign = 0.0;
            for (std::size_t p = 0; p < std::min<std::size_t>(born.size(), 4); ++p)
                for (const f64 life : {0.0, 0.5, 1.0}) {
                    std::array<V3, 2> at{}, along{};
                    V3 v{};
                    for (int j = 0; j < 2; ++j) {
                        Fields f = born[p].fields;
                        const auto vel = f.find(mo.velocity);
                        if (vel == f.end())
                            return false;
                        if (j == 0)
                            v = {vel->second.v[0], vel->second.v[1], vel->second.v[2]};
                        const f64 nudge = 0.5 * std::max(1e-3, std::sqrt(dot(v, v)));
                        for (int k = 0; k < 3 && j == 1; ++k)
                            vel->second.v[k] += nudge * std::array<f64, 3>{0.37, -0.61, 0.83}[k];
                        f["self.lifeRatio"] = Scalar(life);
                        Rng rng(options.seed ^ p);
                        Scene s = scene;
                        s.dt = 0.0;
                        s.time = s.effectAge =
                            life * (std::isfinite(born[p].life) ? born[p].life : 1.0);
                        evolve->Run(f, s, rng);
                        const auto pi = f.find(position), ai = f.find(axis);
                        if (pi == f.end() || ai == f.end())
                            return false;
                        at[j] = {pi->second.v[0], pi->second.v[1], pi->second.v[2]};
                        along[j] = {ai->second.v[0], ai->second.v[1], ai->second.v[2]};
                    }
                    V3 dp{}, da{};
                    for (int k = 0; k < 3; ++k) {
                        dp[k] = at[1][k] - at[0][k];
                        da[k] = along[1][k] - along[0][k];
                    }
                    const f64 aa = dot(da, da), pp = dot(dp, dp);
                    if (aa < 1e-18) {
                        if (pp > 1e-18)
                            return false;
                        continue;
                    }
                    const f64 ci = dot(dp, da) / aa;
                    f64 off = 0.0;
                    for (int k = 0; k < 3; ++k)
                        off += (dp[k] - ci * da[k]) * (dp[k] - ci * da[k]);
                    if (std::sqrt(off) > 1e-4 * (std::sqrt(pp) + std::sqrt(aa)) ||
                        (seen && std::abs(ci - c) > 1e-4 * std::max(1.0, std::abs(c))))
                        return false;
                    c = ci;
                    seen = true;
                    // The axis's sign against v, one for every probe.
                    if (const f64 k = dot(along[0], v); std::abs(k) > 1e-12) {
                        if (sign != 0.0 && (k > 0.0) != (sign > 0.0))
                            return false;
                        sign = k > 0.0 ? 1.0 : -1.0;
                    }
                }
            return seen && sign != 0.0;
        };
        bool everyAxial = true;
        std::vector<std::pair<std::string, StreamReading*>> quads;
        for (const corn_read::Renderer& r : layer.renderers) {
            if (!r.enabled || r.cls != corn_read::RendererClass::Billboard)
                continue;
            const std::string axisField = AxisField(r, 0);
            StreamReading* axis = nullptr;
            for (StreamReading& s : out.streams)
                if (!axisField.empty() && s.field == axisField)
                    axis = &s;
            std::string position;
            for (const corn_read::RendererInput& in : r.inputs)
                if (position.empty() && in.semantic == 0 && in.additional.empty())
                    position = in.field;
            const bool along =
                axis != nullptr && (axis->alongScale != 0.0 || axis->alongLength != 0.0 ||
                                    !axis->alongBy.empty() || !axis->alongRows.empty());
            if (r.billboardMode < 2 || r.billboardMode > 4 || !along || position.empty()) {
                everyAxial = false;
                continue;
            }
            f64 c = 0.0, sign = 0.0;
            if (!offsetOf(position, axis->field, c, sign)) {
                everyAxial = false;
                continue;
            }
            axis->ahead = c * sign;
            // A spheroid's or a capsule's caps reach a size past each end, so
            // only a plain axis quad trails its point by half its length.
            everyAxial = everyAxial && r.billboardMode == 2;
            if (everyAxial && mo.anchorAxis.empty() && position == mo.position &&
                axis->ahead <= -0.25 && axis->ahead >= -0.75) {
                mo.anchorAxis = axis->field;
                mo.anchor = c;
            }
        }
        if (!everyAxial) {
            mo.anchorAxis.clear();
            mo.anchor = 0.0;
        }
    }
    // The drawn position, at the point the velocity moves when it is anchored.
    const auto placeOf = [&](const Fields& f, std::array<f64, 3>& out) {
        const auto it = f.find(mo.position);
        if (it == f.end())
            return false;
        out = {it->second.v[0], it->second.v[1], it->second.v[2]};
        if (const auto a = mo.anchorAxis.empty() ? f.end() : f.find(mo.anchorAxis); a != f.end())
            for (int k = 0; k < 3; ++k)
                out[k] -= mo.anchor * a->second.v[k];
        return true;
    };

    // Each particle at birth, with the emitter at the origin: the drawn
    // position (the shape) and the velocity state, after the evolve that
    // runs at life 0 with dt 0; with @p rate, what the field moves by then.
    const auto birthOf = [&](const std::string& field, bool rate = false) {
        StreamReading s;
        s.field = rate ? std::string() : field;
        if (field.empty())
            return s;
        std::vector<Lanes> births;
        for (std::size_t i = 0; i < born.size(); ++i) {
            if (rate) {
                std::array<f64, 3> u{};
                if (!rateAtBirth(born[i].fields, scene, options.seed ^ (0xA5A5ull + i), field, u)) {
                    s.why = "not a field of the particle";
                    return s;
                }
                births.push_back({u[0], u[1], u[2], 0.0});
                s.width = 3;
                continue;
            }
            Particle p = born[i];
            Rng rng(options.seed ^ (0xA5A5ull + i));
            Scene step = scene;
            step.dt = 0.0;
            if (evolve && evolve->program().StoreOf(field) >= 0)
                evolve->Run(p.fields, step, rng);
            const auto it = p.fields.find(field);
            if (it == p.fields.end()) {
                s.why = "not a field of the particle";
                return s;
            }
            births.push_back(it->second.v);
            if (field == mo.position) {
                std::array<f64, 3> at{};
                placeOf(p.fields, at);
                for (int k = 0; k < 3; ++k)
                    births.back()[k] = at[k];
            }
            s.width = std::max<u8>(s.width, it->second.width);
        }
        const u32 deep =
            (init ? init->StoreDepends(field) : 0u) | (evolve ? evolve->StoreDepends(field) : 0u);
        s.depends = deep;
        const u32 camera = field == scene.unnudged ? 0u : kCamera;
        const u32 world = scene.calm ? 0u : kWorld;
        if (const u32 r = deep & (kUnsupported | world | kPayload | camera); r != 0) {
            s.why = "reads " + ReadsWhat(r);
            return s;
        }
        bool constant = true;
        for (const Lanes& v : births)
            constant = constant && Close(v, births[0], s.width, options.tolerance);
        if (constant) {
            s.form = Form::Constant;
            s.lo = s.hi = births[0];
        } else if (AffineInOne(births, s.width, 1e-4, s.lo, s.hi)) {
            s.form = Form::AffineRandom;
        } else {
            s.why = "a birth draw of rank above one";
        }
        for (std::size_t k = s.width; k < 4; ++k)
            s.lo[k] = s.hi[k] = 0.0;
        return s;
    };
    mo.birthPosition = birthOf(mo.position);
    mo.birthVelocity = mo.pathRead ? birthOf(mo.position, true) : birthOf(mo.velocity);

    // Birth @p i again, with @p pins, through the step at life 0: its position
    // and velocity.
    const auto birthAgain = [&](std::size_t i, const Scene& s, std::array<f64, 3>& position,
                                std::array<f64, 3>& velocity) {
        Particle p;
        Birth(model, layer, init ? &*init : nullptr, birthRng(i), p, s, handed, i);
        if (mo.pathRead)
            rateAtBirth(p.fields, s, options.seed ^ (0xA5A5ull + i), mo.position, velocity);
        Rng rng(options.seed ^ (0xA5A5ull + i));
        Scene step = s;
        step.dt = 0.0;
        if (evolve)
            evolve->Run(p.fields, step, rng);
        const auto read = [&](const std::string& field, std::array<f64, 3>& out) {
            out = {0.0, 0.0, 0.0};
            const auto it = field.empty() ? p.fields.end() : p.fields.find(field);
            if (it == p.fields.end())
                return false;
            out = {it->second.v[0], it->second.v[1], it->second.v[2]};
            return true;
        };
        const bool ok = placeOf(p.fields, position);
        if (!mo.pathRead)
            read(mo.velocity, velocity);
        return ok;
    };
    if (!mo.position.empty()) {
        mo.seeded = std::min<std::size_t>(options.seeds, born.size());
        for (std::size_t i = 0; i < born.size(); ++i) {
            std::array<f64, 3> position{}, velocity{};
            if (!birthAgain(i, scene, position, velocity))
                break;
            mo.birthPoints.push_back(position);
            mo.birthVelocities.push_back(velocity);
        }
    }

    // The shape behind a drawn position: each shape sampler's draw pinned in
    // turn to the origin, the axes and one point more, for a few births.
    if (!mo.position.empty() && mo.birthPosition.form != Form::Constant) {
        using Mat3 = std::array<std::array<f64, 3>, 3>;
        MotionReading::ShapeMap& m = mo.birthShape;
        constexpr std::array<std::array<f64, 3>, 5> kQ{
            {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0.31, -0.57, 0.77}}};
        const auto near = [](f64 a, f64 b) {
            return std::abs(a - b) <= 1e-6 * std::max({1.0, std::abs(a), std::abs(b)});
        };
        for (const corn_read::Sampler& sampler : layer.samplers) {
            if (sampler.kind != corn_read::SamplerKind::Shape)
                continue;
            bool feeds = false, linear = true, same = true, proportional = true;
            Mat3 a0{};
            std::array<f64, 3> c0{};
            for (std::size_t i = 0; i < std::min<std::size_t>(mo.seeded, 8); ++i) {
                std::array<std::array<f64, 3>, 5> at{};
                for (std::size_t j = 0; j < kQ.size(); ++j) {
                    const std::unordered_map<std::string, std::array<f64, 3>> pins{
                        {sampler.name, kQ[j]}};
                    Scene s = scene;
                    s.pins = &pins;
                    std::array<f64, 3> v{};
                    birthAgain(i, s, at[j], v);
                }
                Mat3 a{};
                for (int k = 0; k < 3; ++k)
                    for (int j = 0; j < 3; ++j) {
                        a[k][j] = at[1 + j][k] - at[0][k];
                        feeds = feeds || std::abs(a[k][j]) > 1e-9;
                    }
                for (int k = 0; k < 3; ++k) {
                    f64 predicted = at[0][k];
                    for (int j = 0; j < 3; ++j)
                        predicted += a[k][j] * kQ[4][j];
                    linear = linear && near(predicted, at[4][k]);
                }
                if (i == 0) {
                    a0 = a;
                    c0 = at[0];
                } else {
                    // The same map, or the same scaled by a draw of its own.
                    f64 n0 = 0.0, n1 = 0.0;
                    for (int k = 0; k < 3; ++k)
                        for (int j = 0; j < 3; ++j) {
                            n0 += a0[k][j] * a0[k][j];
                            n1 += a[k][j] * a[k][j];
                        }
                    const f64 ratio = n0 > 0.0 ? std::sqrt(n1 / n0) : 1.0;
                    for (int k = 0; k < 3; ++k) {
                        same = same && near(c0[k], at[0][k]);
                        for (int j = 0; j < 3; ++j) {
                            same = same && near(a0[k][j], a[k][j]);
                            proportional = proportional && near(ratio * a0[k][j], a[k][j]);
                        }
                    }
                }
            }
            if (!feeds)
                continue;
            if (!m.sampler.empty()) {
                m.linear = false;
                m.why = "two shape samplers feed the position";
                break;
            }
            m.sampler = sampler.name;
            m.a = a0;
            m.c = c0;
            // A map scaled per particle by a draw: each birth's scale against
            // the first's, read off the axis the map stretches most.
            bool centred = true;
            if (linear && !same && proportional) {
                int widest = 0;
                f64 most = 0.0;
                for (int j = 0; j < 3; ++j) {
                    const f64 l =
                        std::sqrt(a0[0][j] * a0[0][j] + a0[1][j] * a0[1][j] + a0[2][j] * a0[2][j]);
                    if (l > most) {
                        most = l;
                        widest = j;
                    }
                }
                std::array<f64, 3> axis{};
                axis[static_cast<std::size_t>(widest)] = 1.0;
                for (std::size_t i = 0; i < born.size() && centred; ++i) {
                    std::array<f64, 3> p0{}, p1{}, v{};
                    for (const auto& [q, out] :
                         {std::pair{std::array<f64, 3>{0, 0, 0}, &p0}, std::pair{axis, &p1}}) {
                        const std::unordered_map<std::string, std::array<f64, 3>> pins{
                            {sampler.name, q}};
                        Scene s = scene;
                        s.pins = &pins;
                        birthAgain(i, s, *out, v);
                    }
                    for (int k = 0; k < 3; ++k)
                        centred = centred && near(p0[k], c0[k]);
                    m.scales.push_back(std::sqrt((p1[0] - p0[0]) * (p1[0] - p0[0]) +
                                                 (p1[1] - p0[1]) * (p1[1] - p0[1]) +
                                                 (p1[2] - p0[2]) * (p1[2] - p0[2])) /
                                       most);
                }
                if (!centred)
                    m.scales.clear();
            }
            m.linear = linear && (same || (proportional && centred));
            if (!linear)
                m.why = "the position is not linear in the shape's draw";
            else if (!m.linear)
                m.why = "the position draws more than the shape";
        }
        if (m.sampler.empty() && m.why.empty())
            m.why = "no shape sampler feeds the position";
    }

    // The births again with the emitter turned about z and moved: does each
    // field turn with it, or keep the world's axes?
    if (!mo.birthPoints.empty()) {
        Scene turned = scene;
        const f64 c = std::cos(0.7), s = std::sin(0.7);
        turned.emitter.r = {{{c, -s, 0.0}, {s, c, 0.0}, {0.0, 0.0, 1.0}}};
        turned.emitter.t = {0.3, -0.2, 0.1};
        bool pTurns = true, pWorld = true, vTurns = true, vWorld = true;
        const auto close = [](const std::array<f64, 3>& a, const std::array<f64, 3>& b) {
            for (int k = 0; k < 3; ++k)
                if (std::abs(a[k] - b[k]) > 1e-6 * std::max({1.0, std::abs(a[k]), std::abs(b[k])}))
                    return false;
            return true;
        };
        for (std::size_t i = 0; i < std::min<std::size_t>(mo.seeded, 8); ++i) {
            std::array<f64, 3> p{}, v{};
            birthAgain(i, turned, p, v);
            const std::array<f64, 3>& p0 = mo.birthPoints[i];
            const std::array<f64, 3>& v0 = mo.birthVelocities[i];
            const auto turn = [&](const std::array<f64, 3>& x) {
                return std::array<f64, 3>{c * x[0] - s * x[1], s * x[0] + c * x[1], x[2]};
            };
            std::array<f64, 3> pt = turn(p0), pw = p0;
            for (int k = 0; k < 3; ++k) {
                pt[k] += turned.emitter.t[k];
                pw[k] += turned.emitter.t[k];
            }
            pTurns = pTurns && close(p, pt);
            pWorld = pWorld && close(p, pw);
            vTurns = vTurns && close(v, turn(v0));
            vWorld = vWorld && close(v, v0);
        }
        const auto use = [](bool turns, bool world) {
            return turns && world ? FrameUse::Either
                   : turns        ? FrameUse::Turns
                   : world        ? FrameUse::World
                                  : FrameUse::Other;
        };
        mo.positionFrame = use(pTurns, pWorld);
        mo.velocityFrame = use(vTurns, vWorld);

        // Born at rest, then a quarter second with the emitter turned and
        // moved: does the particle turn about it, or only move with it?
        if (evolve && !mo.position.empty() &&
            (evolve->StoreDepends(mo.position) & kEmitter) != 0) {
            bool sTurns = true, sWorld = true;
            for (std::size_t i = 0; i < std::min<std::size_t>(mo.seeded, 8); ++i) {
                Particle p;
                Birth(model, layer, init ? &*init : nullptr, birthRng(i), p, scene, handed, i);
                std::array<f64, 3> at{}, moved{};
                bool read = true;
                for (const auto& [from, out] :
                     {std::pair{&scene, &at}, std::pair{&turned, &moved}}) {
                    Fields f = p.fields;
                    Rng rng(options.seed ^ (0x5EEDull + i));
                    Scene step = *from;
                    step.dt = 0.25;
                    step.time = step.effectAge = 0.25;
                    evolve->Run(f, step, rng);
                    read = read && placeOf(f, *out);
                }
                if (!read) {
                    sTurns = sWorld = false;
                    break;
                }
                std::array<f64, 3> pt{c * at[0] - s * at[1], s * at[0] + c * at[1], at[2]},
                    pw = at;
                for (int k = 0; k < 3; ++k) {
                    pt[k] += turned.emitter.t[k];
                    pw[k] += turned.emitter.t[k];
                }
                sTurns = sTurns && close(moved, pt);
                sWorld = sWorld && close(moved, pw);
            }
            mo.stepFrame = use(sTurns, sWorld);
        }
    }
    // An orbit's births as its spinning frame sees them: each velocity less
    // its turn's (F8), read again as a constant, one draw or more.
    if (!mo.orbits.empty() && mo.orbits.size() >= mo.birthVelocities.size()) {
        std::vector<Lanes> births;
        for (std::size_t i = 0; i < mo.birthVelocities.size(); ++i) {
            std::array<f64, 3>& v = mo.birthVelocities[i];
            const std::array<f64, 3>& p = mo.birthPoints[i];
            v[0] += mo.orbits[i] * p[1];
            v[1] -= mo.orbits[i] * p[0];
            births.push_back({v[0], v[1], v[2], 0.0});
        }
        StreamReading& s = mo.birthVelocity;
        s.why.clear();
        s.form = Form::Unclassified;
        if (!births.empty()) {
            bool constant = true;
            for (const Lanes& v : births)
                constant = constant && Close(v, births[0], 3, options.tolerance);
            if (constant) {
                s.form = Form::Constant;
                s.lo = s.hi = births[0];
            } else if (AffineInOne(births, 3, 1e-4, s.lo, s.hi)) {
                s.form = Form::AffineRandom;
            } else {
                s.why = "a birth draw of rank above one";
            }
        }
    }
    mo.spatial = !mo.position.empty() && (((init ? init->StoreDepends(mo.position) : 0u) |
                                           (evolve ? evolve->StoreDepends(mo.position) : 0u)) &
                                          kSpatial) != 0;
    mo.followsEmitter =
        evolve && !mo.position.empty() && (evolve->StoreDepends(mo.position) & kEmitter) != 0;
    return out;
}

bool Immortal(const corn_read::EffectModel& model, const corn_read::Layer& layer) {
    if (!layer.init)
        return true;
    Evaluator init(model, layer, *layer.init);
    const Scene scene;
    for (u32 i = 0; i < 4; ++i) {
        Particle p;
        Birth(model, layer, &init, Rng(0x5EEDC0DEull + i * 0x9E37ull), p, scene);
        if (std::isfinite(p.life))
            return false;
    }
    return true;
}

BakeReading ReadBake(const corn_read::EffectModel& model, const corn_read::Layer& layer, u32 count,
                     const std::vector<std::string>& fields, const std::vector<std::string>& angles,
                     f64 born, f64 share, f64 speed, u64 seed, bool lenient) {
    BakeReading out;
    out.fields = fields;
    out.widths.assign(fields.size(), 1);
    out.unbaked.assign(fields.size(), 0);
    std::optional<Evaluator> init, evolve;
    if (layer.init)
        init.emplace(model, layer, *layer.init);
    if (layer.evolve)
        evolve.emplace(model, layer, *layer.evolve);
    const HandedPlaces handed = HandedDown(model, layer);
    // A payload of the running index alone (F8: a star's phase, its index
    // times a turn's share): the i-th particle is handed the i-th index its
    // spawner's instances hand.
    const bool indexOnly = [&] {
        bool any = false;
        for (const auto* program : {&layer.init, &layer.evolve})
            if (*program)
                for (const DagNode& n : (*program)->nodes)
                    if (n.op == NodeOp::Call && n.name.rfind("extractPayloadElement", 0) == 0) {
                        if (n.name.rfind("extractPayloadElementI", 0) != 0)
                            return false;
                        any = true;
                    }
        return any;
    }();
    const std::vector<u32> indices = indexOnly ? IndicesHanded(model, layer) : std::vector<u32>{};
    Scene scene;
    scene.calm = true;
    scene.turbulence = true;
    {
        std::string drawn;
        for (const corn_read::Renderer& r : layer.renderers)
            for (const corn_read::RendererInput& in : r.inputs)
                if (drawn.empty() && in.semantic == 0 && in.additional.empty())
                    drawn = in.field;
        const u32 reads =
            (init ? init->StoreDepends(drawn) : 0u) | (evolve ? evolve->StoreDepends(drawn) : 0u);
        if (!drawn.empty() && (reads & kCamera) != 0)
            scene.unnudged = drawn;
        out.followsEmitter =
            evolve && !drawn.empty() && (evolve->StoreDepends(drawn) & kEmitter) != 0;
    }
    // The kicked event's name as its slot holds it.
    const auto bare = [](const std::string& event) {
        return event.rfind("__e_", 0) == 0 ? event.substr(4) : event;
    };
    // Ten seconds to settle, then twice the longest loop a field may take:
    // first ten seconds of loop (the persist reading's window, `Classify`),
    // then, for a field none of those repeat, two minutes.
    constexpr std::size_t kSettle = 300, kShort = 300, kLong = 3600;
    const std::size_t width = fields.size();
    std::vector<u8> isAngle(width, 0);
    for (std::size_t f = 0; f < width; ++f)
        isAngle[f] = std::find(angles.begin(), angles.end(), fields[f]) != angles.end() ? 1 : 0;
    bool ran = true;
    // Born on the frame its spawner hands it, its clock from then.
    const std::size_t bornAt = static_cast<std::size_t>(std::max(0.0, std::round(born / out.step)));
    for (u32 i = 0; i < count; ++i) {
        if (indexOnly)
            scene.spawnIndex = static_cast<f64>(indices.empty() ? i : indices[i % indices.size()]);
        Particle p;
        {
            // At its birth, its share of its first step before it (B2).
            Scene at = scene;
            at.time = (static_cast<f64>(bornAt) - share) * out.step;
            at.effectAge = std::max(0.0, at.time);
            ran = Birth(model, layer, init ? &*init : nullptr, Rng(seed + i * 0x9E37ull), p, at,
                        handed, i) &&
                  ran;
        }
        Rng rng(seed ^ (0xA5A5ull + i));
        std::vector<std::vector<Lanes>> series(width);
        BakeReading::Particle baked;
        // Where each event's handed Position stands from each drawn field,
        // summed over the settled steps, and each handed element's sum.
        std::unordered_map<std::string, std::vector<f64>> apart;
        std::unordered_map<std::string, std::unordered_map<std::string, std::pair<Value, u32>>>
            sums;
        // A field named for a spatial layer it files in reads as the place
        // filed there as its readers find it, a frame later (the runtime
        // reads the last frame's filings).
        std::unordered_map<std::string, Value> filed;
        std::size_t steps = 0;
        const auto stepTo = [&](std::size_t last) {
            for (; steps < last; ++steps) {
                const std::size_t k = steps;
                if (k < bornAt) {
                    for (std::size_t f = 0; f < width; ++f)
                        series[f].emplace_back();
                    continue;
                }
                Scene step = scene;
                step.dt = k == bornAt ? share * out.step : out.step;
                step.time = step.effectAge = static_cast<f64>(k) * out.step;
                std::vector<Lanes> before(width);
                for (std::size_t f = 0; f < width; ++f)
                    if (const auto it = p.fields.find(fields[f]); it != p.fields.end())
                        before[f] = it->second.v;
                p.fields["self.lifeRatio"] = Scalar(0.0);
                if (evolve) {
                    ran = evolve->Run(p.fields, step, rng) && ran;
                    for (const Evaluator::Filing& f : evolve->Filed()) {
                        if (std::find(fields.begin(), fields.end(), f.layer) == fields.end())
                            continue;
                        const auto last = filed.find(f.layer);
                        p.fields[f.layer] = last != filed.end() ? last->second : f.place;
                        filed[f.layer] = f.place;
                    }
                    if (k >= kSettle && k < kSettle + kShort) {
                        for (const auto& [event, n] : evolve->Kicked())
                            baked.kicks[bare(event)] += n / (static_cast<f64>(kShort) * out.step);
                        for (const Evaluator::Handing& h : evolve->Handed()) {
                            const std::string name = bare(h.event);
                            for (const auto& [element, value] : h.elements) {
                                auto& [sum, n] = sums[name][element];
                                sum.width = value.width;
                                for (std::size_t l = 0; l < 4; ++l)
                                    sum.v[l] += value.v[l];
                                ++n;
                            }
                            const auto at = h.elements.find("Position");
                            if (at == h.elements.end())
                                continue;
                            std::vector<f64>& d = apart[name];
                            d.resize(width, 0.0);
                            // Off the step the field took: a trail hands a
                            // place along it.
                            for (std::size_t f = 0; f < width; ++f) {
                                Lanes after = before[f];
                                if (const auto it = p.fields.find(fields[f]); it != p.fields.end())
                                    after = it->second.v;
                                f64 along = 0.0, length = 0.0;
                                for (std::size_t l = 0; l < 3; ++l) {
                                    along += (at->second.v[l] - before[f][l]) * (after[l] - before[f][l]);
                                    length += std::pow(after[l] - before[f][l], 2.0);
                                }
                                const f64 s = length > 0.0 ? std::clamp(along / length, 0.0, 1.0) : 0.0;
                                f64 gap = 0.0;
                                for (std::size_t l = 0; l < 3; ++l)
                                    gap += std::pow(at->second.v[l] - (before[f][l] + s * (after[l] - before[f][l])),
                                                    2.0);
                                d[f] += std::sqrt(gap);
                            }
                        }
                    }
                }
                for (std::size_t f = 0; f < width; ++f) {
                    series[f].emplace_back();
                    if (const auto it = p.fields.find(fields[f]); it != p.fields.end()) {
                        series[f].back() = it->second.v;
                        out.widths[f] = std::max(out.widths[f], it->second.width);
                    }
                }
            }
        };
        // A field's swing past the settle: one under 0.1% of its peak is still.
        const auto rangeOf = [&](std::size_t f) {
            f64 peak = 1e-9, range = 0.0;
            for (std::size_t l = 0; l < out.widths[f]; ++l) {
                f64 lo = 1e300, hi = -1e300;
                for (std::size_t k = kSettle; k < series[f].size(); ++k) {
                    peak = std::max(peak, std::abs(series[f][k][l]));
                    lo = std::min(lo, series[f][k][l]);
                    hi = std::max(hi, series[f][k][l]);
                }
                range = std::max(range, hi - lo);
            }
            if (isAngle[f])
                range = std::min(range, 2.0 * std::numbers::pi);
            return range <= 1e-3 * peak ? 0.0 : range;
        };
        // Every frame against the same frame of the loop that starts at
        // @p from, so a slow drift does not pass at a short lag by changing
        // little over it.
        const auto repeats = [&](std::size_t f, f64 range, std::size_t lag, std::size_t from) {
            for (std::size_t k = from + lag; k < series[f].size(); ++k)
                for (std::size_t l = 0; l < out.widths[f]; ++l) {
                    f64 d = series[f][k][l] - series[f][from + (k - from) % lag][l];
                    if (isAngle[f])
                        d = std::remainder(d, 2.0 * std::numbers::pi);
                    if (std::abs(d) > 0.01 * range)
                        return false;
                }
            return true;
        };
        baked.loops.assign(width, 0);
        baked.values.assign(width, {});
        std::vector<f64> ranges(width, 0.0);
        std::vector<u8> found(width, 0);
        for (const std::size_t longest : {kShort, kLong}) {
            stepTo(kSettle + 2 * longest + 1);
            for (std::size_t f = 0; f < width; ++f) {
                if (found[f])
                    continue;
                ranges[f] = rangeOf(f);
                if (ranges[f] == 0.0) {
                    found[f] = 1;
                    continue;
                }
                for (std::size_t lag = 2; lag <= longest && !found[f]; ++lag)
                    if (repeats(f, ranges[f], lag, kSettle)) {
                        baked.loops[f] = static_cast<u32>(lag);
                        found[f] = 1;
                    }
            }
            if (std::all_of(found.begin(), found.end(), [](u8 x) { return x != 0; }))
                break;
        }
        // A place that turns about the effect's z at one angular speed around
        // a centre that repeats (F8: the Tree of Life's stars, an orbit and a
        // bob of incommensurate periods): its arm is the strongest turning
        // tone of its xy, found at the peak of their windowed transform near
        // the angle's mean slope; less that arm, the place loops.
        baked.orbit.assign(width, 0.0);
        baked.arm.assign(width, {0.0, 0.0});
        for (std::size_t f = 0; f < width; ++f) {
            if (found[f] || isAngle[f] || out.widths[f] < 3)
                continue;
            const std::vector<Lanes>& s = series[f];
            const std::size_t from = kSettle, n = s.size() - kSettle;
            f64 cx = 0.0, cy = 0.0;
            for (std::size_t k = from; k < s.size(); ++k) {
                cx += s[k][0] / static_cast<f64>(n);
                cy += s[k][1] / static_cast<f64>(n);
            }
            f64 turned = 0.0, last = std::atan2(s[from][1] - cy, s[from][0] - cx);
            for (std::size_t k = from + 1; k < s.size(); ++k) {
                const f64 a = std::atan2(s[k][1] - cy, s[k][0] - cx);
                turned += std::remainder(a - last, 2.0 * std::numbers::pi);
                last = a;
            }
            const f64 span = static_cast<f64>(n - 1) * out.step;
            // Two turns at least over the window, or it is no orbit.
            if (std::abs(turned) < 4.0 * std::numbers::pi)
                continue;
            const auto tone = [&](f64 w, f64& ux, f64& uy) {
                f64 re = 0.0, im = 0.0, weight = 0.0;
                for (std::size_t k = from; k < s.size(); ++k) {
                    const f64 t = static_cast<f64>(k) * out.step;
                    const f64 hann =
                        0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<f64>(k - from) /
                                             static_cast<f64>(n - 1));
                    const f64 c = std::cos(w * t), sn = std::sin(w * t);
                    const f64 x = s[k][0] - cx, y = s[k][1] - cy;
                    // (x + iy)·e^(−iwt)
                    re += hann * (x * c + y * sn);
                    im += hann * (y * c - x * sn);
                    weight += hann;
                }
                ux = re / weight;
                uy = im / weight;
                return ux * ux + uy * uy;
            };
            // Golden section over a bin either side of the slope.
            const f64 bin = 2.0 * std::numbers::pi / span;
            f64 lo = turned / span - 2.0 * bin, hi = turned / span + 2.0 * bin;
            constexpr f64 kGold = 0.6180339887498949;
            f64 ux = 0.0, uy = 0.0;
            for (int it = 0; it < 80; ++it) {
                const f64 a = hi - kGold * (hi - lo), b = lo + kGold * (hi - lo);
                if (tone(a, ux, uy) > tone(b, ux, uy))
                    hi = b;
                else
                    lo = a;
            }
            const f64 w = 0.5 * (lo + hi);
            tone(w, ux, uy);
            if (ux * ux + uy * uy < 1e-12)
                continue;
            std::vector<Lanes> rest = s;
            for (std::size_t k = 0; k < rest.size(); ++k) {
                const f64 t = static_cast<f64>(k) * out.step;
                const f64 c = std::cos(w * t), sn = std::sin(w * t);
                rest[k][0] -= ux * c - uy * sn;
                rest[k][1] -= ux * sn + uy * c;
            }
            std::swap(series[f], rest);
            ranges[f] = rangeOf(f);
            for (std::size_t lag = 2; lag <= kLong && !found[f]; ++lag)
                if (ranges[f] == 0.0 || repeats(f, ranges[f], lag, kSettle)) {
                    baked.loops[f] = ranges[f] == 0.0 ? 0u : static_cast<u32>(lag);
                    found[f] = 1;
                }
            if (found[f]) {
                baked.orbit[f] = w;
                baked.arm[f] = {ux, uy};
            } else {
                std::swap(series[f], rest);
            }
        }
        for (std::size_t f = 0; f < width; ++f) {
            if (found[f])
                continue;
            if (lenient) {
                out.unbaked[f] = 1;
                continue;
            }
            out.why = "its " + fields[f] + " does not repeat within two minutes";
            out.particles.clear();
            return out;
        }
        for (std::size_t f = 0; f < width; ++f) {
            const std::size_t lag = baked.loops[f];
            // On a whole number of loops from the effect's start, so the
            // loop's time is the particle's age (a global loop starts with
            // the model).
            const std::size_t first = lag > 0 ? (kSettle + lag - 1) / lag * lag : kSettle;
            baked.values[f].assign(series[f].begin() + static_cast<std::ptrdiff_t>(first),
                                   series[f].begin() + static_cast<std::ptrdiff_t>(
                                                           first + std::max<std::size_t>(lag, 1)));
            if (lag > 0) {
                baked.intro = baked.intro || !repeats(f, ranges[f], lag, 0);
            } else {
                for (std::size_t k = 0; k < kSettle && !baked.intro; ++k)
                    for (std::size_t l = 0; l < out.widths[f]; ++l)
                        baked.intro = baked.intro ||
                                      std::abs(series[f][k][l] - series[f][kSettle][l]) >
                                          1e-3 * std::max(1e-9, std::abs(series[f][kSettle][l]));
            }
        }
        // Each event's handed Position: the drawn field it stands on (within
        // a thousandth of the field's swing or a millionth of a unit).
        for (const auto& [event, d] : apart) {
            std::size_t best = width;
            for (std::size_t f = 0; f < width; ++f)
                if (out.widths[f] >= 3 && (best == width || d[f] < d[best]))
                    best = f;
            const f64 n = std::max<f64>(1.0, static_cast<f64>(sums[event]["Position"].second));
            if (best < width && d[best] / n <= std::max(1e-6, 1e-3 * ranges[best]))
                baked.handsAt[event] = fields[best];
        }
        for (const auto& [event, elements] : sums)
            for (const auto& [element, sum] : elements) {
                Value mean = sum.first;
                for (f64& x : mean.v)
                    x /= std::max<f64>(1.0, sum.second);
                baked.hands[event][element] = mean;
            }
        // The effect stopped past the loop: a step that reads it may kill,
        // often after a fade, and a layer that evolves on its death steps once
        // more in that frame, at life ratio 1 in an empty window (the game's,
        // cornflakes' B1), its kicks the death's.
        for (std::size_t s = 0; evolve && s < 60 && !baked.killedOnStop; ++s) {
            Scene stop = scene;
            stop.dt = out.step;
            stop.time = stop.effectAge = static_cast<f64>(steps + s) * out.step;
            stop.running = false;
            p.fields["self.lifeRatio"] = Scalar(0.0);
            evolve->Run(p.fields, stop, rng);
            baked.killedOnStop = evolve->Killed();
            if (baked.killedOnStop && layer.needsEvolveOnDeath) {
                stop.dt = 0.0;
                p.fields["self.lifeRatio"] = Scalar(1.0);
                evolve->Run(p.fields, stop, rng);
                for (const auto& [event, n] : evolve->Kicked())
                    baked.deathKicks[bare(event)] += n;
            }
        }
        // Moving at @p speed along x from its birth: what it kicks a second
        // once past its first second (a trail by distance, D§7.4).
        if (evolve && speed > 0.0) {
            Scene moving = scene;
            Particle m;
            Birth(model, layer, init ? &*init : nullptr, Rng(seed + i * 0x9E37ull), m, moving,
                  handed, i);
            Rng mrng(seed ^ (0xA5A5ull + i));
            for (std::size_t k = 0; k < 60; ++k) {
                moving.dt = k == 0 ? 0.0 : out.step;
                moving.time = moving.effectAge = static_cast<f64>(k) * out.step;
                moving.emitter.t = {speed * moving.time, 0.0, 0.0};
                m.fields["self.lifeRatio"] = Scalar(0.0);
                evolve->Run(m.fields, moving, mrng);
                if (k >= 30)
                    for (const auto& [event, n] : evolve->Kicked())
                        baked.movingKicks[bare(event)] += n / (30.0 * out.step);
            }
        }
        out.particles.push_back(std::move(baked));
    }
    // A drawn field that reads an operation the evaluator does not run, or
    // the world, through any state it reads.
    std::unordered_map<std::string, u32> memo;
    std::function<u32(const std::string&)> deep = [&](const std::string& f) -> u32 {
        if (const auto it = memo.find(f); it != memo.end())
            return it->second;
        memo[f] = 0;
        u32 d = (init ? init->StoreDepends(f) : 0u) | (evolve ? evolve->StoreDepends(f) : 0u);
        for (Evaluator* e : {init ? &*init : nullptr, evolve ? &*evolve : nullptr})
            if (e != nullptr)
                for (const std::string& g : e->StoreReads(f))
                    if (g != f && g.rfind("self.", 0) != 0)
                        d |= deep(g);
        memo[f] = d;
        return d;
    };
    for (std::size_t f = 0; f < width && out.why.empty(); ++f) {
        const u32 d = deep(fields[f]);
        std::string why;
        if (!ran && (d & kUnsupported) != 0)
            why = "its " + fields[f] + " reads an operation the evaluator does not run";
        else if ((d & kPayload) != 0 && handed.at.empty() && !indexOnly)
            why = "its " + fields[f] + " reads its parent's payload";
        if (!why.empty() && lenient)
            out.unbaked[f] = 1;
        else
            out.why = std::move(why);
    }
    if (!out.why.empty())
        out.particles.clear();
    return out;
}

FadeReading ReadFade(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                     const std::string& field, u32 probes, u64 seed) {
    FadeReading out;
    bool reads = false;
    if (layer.evolve)
        for (const DagNode& n : layer.evolve->nodes)
            reads = reads || (n.op == NodeOp::Call && n.name == "effect.isRunning");
    if (!reads || field.empty())
        return out;
    std::optional<Evaluator> init;
    if (layer.init)
        init.emplace(model, layer, *layer.init);
    Evaluator evolve(model, layer, *layer.evolve);
    const HandedPlaces handed = HandedDown(model, layer);
    const bool writesLife = layer.evolve->StoreOf("self.lifeRatio") >= 0;
    const f64 dt = out.step;
    constexpr std::size_t kSteps = 300; // ten seconds past the stop
    struct Sum {
        f64 sum = 0.0, lo = 1e300, hi = -1e300;
        u32 n = 0;
    };
    std::vector<std::array<Sum, 4>> sums(kSteps);
    std::size_t last = 0;
    bool killed = false;
    for (u32 i = 0; i < probes; ++i) {
        Scene scene;
        scene.calm = true;
        Particle p;
        Birth(model, layer, init ? &*init : nullptr, Rng(seed + i * 0x9E37ull), p, scene, handed,
              i);
        Rng rng(seed ^ (0xA5A5ull + i));
        // In f32, as the runtime sums it (`HandedDown`); alive while the life
        // runs and nothing kills it.
        const f32 lifeStep =
            std::isfinite(p.life) ? static_cast<f32>(dt) / static_cast<f32>(p.life) : 0.0f;
        u64 frame = 0;
        const auto step = [&](Particle& q, Rng& r, f32& lifeRatio, bool running) {
            Scene s = scene;
            s.dt = dt;
            s.time = s.effectAge = static_cast<f64>(frame + 1) * dt;
            s.running = running;
            lifeRatio = std::min(1.0f, lifeRatio + lifeStep);
            q.fields["self.lifeRatio"] = Scalar(lifeRatio);
            evolve.Run(q.fields, s, r);
            if (writesLife)
                lifeRatio = static_cast<f32>(std::min(q.fields["self.lifeRatio"].v[0], 1.0));
            return !evolve.Killed() && lifeRatio < 1.0f;
        };
        // Stopped early, mid and late in its life; one that never dies at
        // half a second, a second and a half and two and a half.
        const f64 at = std::isfinite(p.life) ? p.life * (0.05 + 0.3 * (i % 3)) : 0.5 + (i % 3);
        const u64 stopAt = std::max<u64>(1, static_cast<u64>(std::llround(at / dt)));
        f32 lifeRatio = 0.0f;
        bool alive = true;
        for (; frame < stopAt && alive; ++frame)
            alive = step(p, rng, lifeRatio, true);
        if (!alive)
            continue;
        Particle a = p, b = p;
        Rng ra = rng, rb = rng;
        f32 la = lifeRatio, lb = lifeRatio;
        bool stopped = true;
        for (std::size_t k = 0; k < kSteps; ++k, ++frame) {
            if (!step(a, ra, la, true))
                break;
            if (stopped) {
                stopped = step(b, rb, lb, false);
                killed = killed || !stopped;
            }
            const auto ran = a.fields.find(field);
            const auto stop = b.fields.find(field);
            if (ran == a.fields.end() || stop == b.fields.end())
                break;
            out.width = std::max<u8>(1, ran->second.width);
            for (std::size_t l = 0; l < out.width && l < 4; ++l) {
                const f64 running = ran->second.v[l];
                if (std::abs(running) < 1e-6)
                    continue;
                const f64 r = stopped ? stop->second.v[l] / running : 0.0;
                Sum& s = sums[k][l];
                s.sum += r;
                s.lo = std::min(s.lo, r);
                s.hi = std::max(s.hi, r);
                ++s.n;
                last = std::max(last, k + 1);
            }
        }
    }
    // A lane with nothing to divide on a step takes its others' mean, else
    // the step before's.
    bool fades = killed;
    Lanes previous{1.0, 1.0, 1.0, 1.0};
    for (std::size_t k = 0; k < last; ++k) {
        Lanes f{};
        f64 known = 0.0;
        u32 count = 0;
        for (std::size_t l = 0; l < out.width && l < 4; ++l)
            if (sums[k][l].n > 0) {
                f[l] = sums[k][l].sum / sums[k][l].n;
                known += f[l];
                ++count;
                out.spread = std::max(out.spread, sums[k][l].hi - sums[k][l].lo);
            }
        for (std::size_t l = 0; l < out.width && l < 4; ++l)
            if (sums[k][l].n == 0)
                f[l] = count > 0 ? known / count : previous[l];
        for (std::size_t l = 0; l < out.width && l < 4; ++l)
            fades = fades || std::abs(f[l] - 1.0) > 1e-3;
        out.factor.push_back(f);
        previous = f;
    }
    if (!fades)
        out.factor.clear();
    return out;
}

std::string AxisField(const corn_read::Renderer& r, u32 which) {
    const auto input = [&](u32 semantic, std::string_view additional = {}) {
        for (const corn_read::RendererInput& in : r.inputs)
            if (additional.empty() ? (in.semantic == semantic && in.additional.empty())
                                   : in.additional == additional)
                return in.field;
        return std::string();
    };
    std::string field = input(which == 0 ? 4 : 5);
    for (const char* name : which == 0 ? std::array<const char*, 2>{"Axis0", "Axis"}
                                       : std::array<const char*, 2>{"Axis1", "NormalAxis"})
        if (field.empty())
            field = input(0, name);
    if (field.empty() && which == 0)
        field = input(8);
    return field;
}

} // namespace whiteout::flakes::corn_dag

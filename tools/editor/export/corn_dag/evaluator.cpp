// A resolved program run one particle at a time (D§3.2): its nodes, and what
// each depends on.

#include "evaluator.h"

#include "dag_values.h"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace whiteout::flakes::corn_dag {

namespace {

/// The call's receiver kind, as the layer's samplers name it.
corn_read::SamplerKind ReceiverKind(const corn_read::Layer& layer, const std::string& object) {
    const corn_read::Sampler* s = layer.FindSampler(object);
    return s != nullptr ? s->kind : corn_read::SamplerKind::Unknown;
}

} // namespace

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
    if (std::none_of(
            program_.externals.begin(), program_.externals.end(),
            [&](const corn_read::External& e) { return e.is == "spatial" && e.name == field; }))
        return 0u;
    u32 d = 0;
    for (const DagNode& c : program_.nodes)
        if (c.op == NodeOp::Call && c.name == "appendPayload" && c.object == field &&
            c.args.size() >= 2)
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
    // A camera either way along each axis, this far off.
    constexpr int kFarCameras = 6;
    constexpr f64 kFar = 1e8;
    for (int k = 0; k < kFarCameras; ++k) {
        Fields f = fields;
        Rng r = rng;
        Scene far = plain;
        far.eye = {0.0, 0.0, 0.0};
        far.eye[static_cast<std::size_t>(k / 2)] = k % 2 != 0 ? -kFar : kFar;
        RunOnce(f, far, r);
        if (const auto it = f.find(scene.unnudged); it != f.end())
            for (int i = 0; i < 3; ++i)
                sum[i] += it->second.v[i] / static_cast<f64>(kFarCameras);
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
    spreads_.clear();
    away_.clear();
    kickedAway_.clear();
    kicked_.clear();
    kickTimes_.clear();
    pending_.clear();
    built_.clear();
    pendingLerps_.clear();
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
            else if (m == "exp2")
                r = std::exp2(x);
            else if (m == "log2")
                r = std::log2(x);
            else if (m == "clamp")
                r = std::min(std::max(x, y), Lane(c, k));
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

} // namespace whiteout::flakes::corn_dag

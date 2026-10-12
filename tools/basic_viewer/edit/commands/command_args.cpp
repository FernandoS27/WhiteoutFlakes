#include "edit/commands/command_args.h"

#include "edit/euler.h"

#include <whiteout/models/wem/bounds.h>
#include <whiteout/models/wem/geometry/mesh.h>

#include <algorithm>
#include <cmath>
#include <span>

namespace whiteout::flakes::edit::commands {

namespace {

/// What a model reads: four decimals, and no -0.
f64 Rounded(f32 v) {
    const f64 r = std::round(static_cast<f64>(v) * 1e4) / 1e4;
    return r == 0.0 ? 0.0 : r;
}

} // namespace

json::Value Approx(f32 v) {
    return json::Value::number(Rounded(v));
}

json::Value Vec(const Vector3f& v) {
    json::Value out = json::Value::array();
    out.push(json::Value::number(Rounded(v.x)));
    out.push(json::Value::number(Rounded(v.y)));
    out.push(json::Value::number(Rounded(v.z)));
    return out;
}

json::Value Quat(const Quaternion& q) {
    json::Value out = json::Value::array();
    out.push(json::Value::number(Rounded(q.x)));
    out.push(json::Value::number(Rounded(q.y)));
    out.push(json::Value::number(Rounded(q.z)));
    out.push(json::Value::number(Rounded(q.w)));
    return out;
}

json::Value Str(std::string_view s) {
    return json::Value::string(std::string(s));
}

json::Value Num(f64 n) {
    return json::Value::number(n);
}

wem::Extent MeshBox(const wem::Mesh& mesh) {
    const wem::Extent& stored = mesh.bounds;
    const std::span<const Vector3f> points =
        mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    if (points.empty() || stored.maximum.x > stored.minimum.x || stored.maximum.y > stored.minimum.y ||
        stored.maximum.z > stored.minimum.z)
        return stored;
    wem::Extent box;
    wem::ResetExtent(box);
    for (const Vector3f& point : points)
        wem::GrowExtent(box, point);
    wem::FinishExtent(box);
    return box;
}

std::string Args::String(std::string_view key, std::string fallback) const {
    const json::Value* v = args_.find(key);
    return v && v->isString() ? v->asString() : fallback;
}

bool Args::Bool(std::string_view key, bool fallback) const {
    const json::Value* v = args_.find(key);
    return v && v->isBool() ? v->asBool() : fallback;
}

f32 Args::Number(std::string_view key, f32 fallback) const {
    const json::Value* v = args_.find(key);
    return v && v->isNumber() ? v->asF32() : fallback;
}

std::optional<Vector3f> Args::Vec3(std::string_view key) {
    const json::Value* v = args_.find(key);
    if (!v || v->isNull())
        return std::nullopt;
    if (!v->isArray() || v->size() != 3) {
        Fail(std::string(key) + " must be [x, y, z]");
        return std::nullopt;
    }
    for (usize i = 0; i < 3; ++i)
        if (!v->at(i).isNumber() || !std::isfinite(v->at(i).asNumber())) {
            Fail(std::string(key) + " must hold three finite numbers");
            return std::nullopt;
        }
    return Vector3f{v->at(0).asF32(), v->at(1).asF32(), v->at(2).asF32()};
}

std::optional<Quaternion> Args::Rotation(std::string_view key) {
    const json::Value* v = args_.find(key);
    if (!v || v->isNull())
        return std::nullopt;
    const json::Value* euler = v->isArray() ? v : v->find("euler_deg");
    if (euler && euler->isArray() && euler->size() == 3)
        return QuaternionFromEulerDeg(Vector3f{euler->at(0).asF32(), euler->at(1).asF32(), euler->at(2).asF32()});
    if (const json::Value* q = v->find("quat"); q && q->isArray() && q->size() == 4) {
        Quaternion out;
        out.x = q->at(0).asF32();
        out.y = q->at(1).asF32();
        out.z = q->at(2).asF32();
        out.w = q->at(3).asF32();
        const f32 length = std::sqrt(out.x * out.x + out.y * out.y + out.z * out.z + out.w * out.w);
        if (length < 1e-6f || !std::isfinite(length)) {
            Fail(std::string(key) + ".quat has no length");
            return std::nullopt;
        }
        out.x /= length;
        out.y /= length;
        out.z /= length;
        out.w /= length;
        return out;
    }
    Fail(std::string(key) + " must be [x, y, z] in degrees (Euler XYZ), {\"euler_deg\":[x,y,z]} or "
                            "{\"quat\":[x,y,z,w]}");
    return std::nullopt;
}

u32 Args::Resolve(HandleKind kind, std::string_view key, const json::Value& value) {
    if (!value.isString() || value.asString().empty()) {
        Fail(std::string(key) + " must be a " + HandleKindName(kind) + " handle (a name scene_query lists)");
        return wem::kInvalidIndex;
    }
    const HandleTable::Lookup found = session_.Handles().Resolve(kind, value.asString());
    if (!found.Found())
        Fail(std::string(key) + ": " + found.error);
    return found.index;
}

u32 Args::Handle(HandleKind kind, std::string_view key) {
    const json::Value* v = args_.find(key);
    if (!v || v->isNull()) {
        Fail(std::string(key) + " is required: a " + HandleKindName(kind) + " handle");
        return wem::kInvalidIndex;
    }
    return Resolve(kind, key, *v);
}

std::optional<u32> Args::OptionalHandle(HandleKind kind, std::string_view key) {
    const json::Value* v = args_.find(key);
    if (!v || v->isNull())
        return std::nullopt;
    const u32 index = Resolve(kind, key, *v);
    if (index == wem::kInvalidIndex)
        return std::nullopt;
    return index;
}

std::vector<u32> Args::Handles(HandleKind kind, std::string_view key) {
    std::vector<u32> out;
    const json::Value* v = args_.find(key);
    if (!v || v->isNull()) {
        Fail(std::string(key) + " is required: a " + HandleKindName(kind) + " handle or a list of them");
        return out;
    }
    if (!v->isArray()) {
        const u32 index = Resolve(kind, key, *v);
        if (index != wem::kInvalidIndex)
            out.push_back(index);
        return out;
    }
    for (usize i = 0; i < v->size(); ++i) {
        const u32 index = Resolve(kind, std::string(key) + "[" + std::to_string(i) + "]", v->at(i));
        if (index == wem::kInvalidIndex)
            return {};
        if (std::find(out.begin(), out.end(), index) == out.end())
            out.push_back(index);
    }
    if (out.empty())
        Fail(std::string(key) + " is empty");
    return out;
}

} // namespace whiteout::flakes::edit::commands

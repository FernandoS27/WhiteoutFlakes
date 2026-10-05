#pragma once

// ============================================================================
// Any reflected WEM value as JSON, and a JSON patch back onto it
// (MCP_NEXT_PLAN.md Phase 3): what `record_get` and `record_set` read and write
// through. Both walk the struct's own `reflect()`, so a field WEM adds shows up
// here with no line changing. Device-free.
//
// Neither visitor reads (`kReading` false), so no struct's read-time repair
// runs on a patch; the edits that write the record back re-derive instead. A
// field `reflect()` visits from outside the struct -- a variant's
// discriminator, an entry of a `count` run -- reads, and refuses a patch:
// changing a discriminator would swap in a default alternative.
//
// Angles stored in radians read and patch in degrees (§3.4), by the struct and
// field `InDegrees` names.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>
#include <whiteout/models/wem/bounds.h>
#include <whiteout/models/wem/reflect.h>
#include <whiteout/vector_types.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::models::wem {
struct PhysicsJoint;
struct Wc3ParticleEmitter1Payload;
} // namespace whiteout::models::wem

namespace whiteout::flakes::edit::commands {

namespace json = ::whiteout::models::gltf::json;

// ---- The angles shown in degrees (§3.4) ---------------------------------------------

/// Whether @p name of @p object is an angle stored in radians. One name can be
/// two units (a Prismatic joint's limits are distances; a `PRE2`'s latitude is
/// already degrees), so the struct decides, and its value where it must.
template <class T>
bool InDegrees(const T&, std::string_view) {
    return false;
}
bool InDegrees(const ::whiteout::models::wem::PhysicsJoint& joint, std::string_view name);
bool InDegrees(const ::whiteout::models::wem::Wc3ParticleEmitter1Payload& emitter, std::string_view name);

inline constexpr f64 kDegreesPerRadian = 57.29577951308232;

namespace reflect_json {

/// A raw vector longer than this reads as `{count, head}`.
inline constexpr usize kRawCap = 256;

/// NaN and infinity read as null: the JSON writer would print them as 0.
json::Value Number(f64 value);
std::string Hex(const u8* bytes, usize size);
bool FromHex(std::string_view text, u8* bytes, usize size);
std::string Join(const std::vector<std::string>& names);
/// Equal but for case: WEM spells its enums three ways.
bool SameName(std::string_view a, std::string_view b);

using DegreesFn = bool (*)(const void* self, std::string_view name);
template <class T>
bool DegreesOf(const void* self, std::string_view name) {
    return InDegrees(*static_cast<const T*>(self), name);
}

template <class T>
inline constexpr bool kIsStdArray = false;
template <class T, std::size_t N>
inline constexpr bool kIsStdArray<std::array<T, N>> = true;

/// `Vector2`, `Vector3` and `Vector4` of any lane type: their lane count.
template <class T>
inline constexpr usize kLanes = 0;
template <class U>
inline constexpr usize kLanes<Vector2<U>> = 2;
template <class U>
inline constexpr usize kLanes<Vector3<U>> = 3;
template <class U>
inline constexpr usize kLanes<Vector4<U>> = 4;
template <class T>
inline constexpr bool kIsVecN = kLanes<T> != 0;

template <class T>
inline constexpr bool kIsPair = false;
template <class A, class B>
inline constexpr bool kIsPair<std::pair<A, B>> = true;

/// A bit-flag enum (it has `operator|`): always an integer, since a name
/// cannot say two bits.
template <class E>
concept FlagEnum = std::is_enum_v<E> && requires(E a) {
    { a | a } -> std::same_as<E>;
};
template <class E>
concept NamedEnum = std::is_enum_v<E> && requires(E e) { std::string(ToString(e)); };
template <class E>
concept CountedEnum = std::is_enum_v<E> && requires { E::Count; };

template <class E>
u64 EnumLimit() {
    if constexpr (CountedEnum<E>)
        return static_cast<u64>(E::Count);
    else if constexpr (sizeof(E) == 1)
        return 256;
    else
        return 1024;
}

template <class E>
json::Value EnumToJson(E value) {
    using U = std::underlying_type_t<E>;
    if constexpr (NamedEnum<E> && !FlagEnum<E>) {
        if (static_cast<u64>(static_cast<U>(value)) < EnumLimit<E>()) {
            std::string name(ToString(value));
            if (!name.empty() && name != "?")
                return json::Value::string(std::move(name));
        }
    }
    return json::Value::number(static_cast<f64>(static_cast<U>(value)));
}

template <class E>
bool EnumFromJson(const json::Value& given, E& out, std::string& why) {
    using U = std::underlying_type_t<E>;
    if (given.isNumber()) {
        const f64 n = given.asNumber();
        if (n != std::floor(n) || n < static_cast<f64>(std::numeric_limits<U>::min()) ||
            n > static_cast<f64>(std::numeric_limits<U>::max())) {
            why = "takes an integer the field holds";
            return false;
        }
        if constexpr (CountedEnum<E> && !FlagEnum<E>) {
            if (n < 0 || n >= static_cast<f64>(EnumLimit<E>())) {
                why = "takes 0 to " + std::to_string(EnumLimit<E>() - 1);
                return false;
            }
        }
        out = static_cast<E>(static_cast<U>(n));
        return true;
    }
    if constexpr (NamedEnum<E> && !FlagEnum<E>) {
        if (given.isString()) {
            std::vector<std::string> names;
            for (u64 i = 0; i < EnumLimit<E>(); ++i) {
                const E candidate = static_cast<E>(static_cast<U>(i));
                std::string name(ToString(candidate));
                if (name.empty() || name == "?")
                    continue;
                if (SameName(name, given.asString())) {
                    out = candidate;
                    return true;
                }
                if (names.size() < 48)
                    names.push_back(std::move(name));
            }
            why = "is not one of: " + Join(names);
            return false;
        }
        why = "takes a name or an integer";
    } else {
        why = FlagEnum<E> ? "takes an integer: its bits" : "takes an integer";
    }
    return false;
}

template <class T>
json::Value RawToJson(const T& value) {
    if constexpr (std::is_arithmetic_v<T>) {
        return Number(static_cast<f64>(value));
    } else if constexpr (::whiteout::models::wem::kIsOptional<T>) {
        return value ? RawToJson(*value) : json::Value::null();
    } else if constexpr (kIsVecN<T>) {
        json::Value out = json::Value::array();
        for (const auto lane : value.data)
            out.push(Number(static_cast<f64>(lane)));
        return out;
    } else if constexpr (std::is_same_v<T, Quaternion>) {
        json::Value out = json::Value::array();
        for (const f32 lane : {value.x, value.y, value.z, value.w})
            out.push(Number(lane));
        return out;
    } else if constexpr (std::is_same_v<T, Matrix44f> || std::is_same_v<T, Matrix33f>) {
        json::Value out = json::Value::array();
        for (const auto& row : value.data) {
            json::Value r = json::Value::array();
            for (const f32 cell : row)
                r.push(Number(cell));
            out.push(std::move(r));
        }
        return out;
    } else if constexpr (std::is_same_v<T, ::whiteout::models::wem::Extent>) {
        json::Value out = json::Value::object();
        out.set("minimum", RawToJson(value.minimum));
        out.set("maximum", RawToJson(value.maximum));
        out.set("sphereRadius", Number(value.sphereRadius));
        return out;
    } else if constexpr (kIsStdArray<T> && std::is_arithmetic_v<typename T::value_type> &&
                         !std::is_same_v<typename T::value_type, u8>) {
        json::Value out = json::Value::array();
        for (const auto& lane : value)
            out.push(Number(static_cast<f64>(lane)));
        return out;
    } else {
        // `std::array<u8, N>`, and any other raw type: its bytes.
        return json::Value::string(Hex(reinterpret_cast<const u8*>(&value), sizeof(T)));
    }
}

/// Lanes of numbers into @p out; false unless @p given is an array of exactly
/// @p count numbers.
bool NumbersOf(const json::Value& given, usize count, f64* out);

template <class T>
bool RawFromJson(const json::Value& given, T& value, std::string& why) {
    if constexpr (std::is_same_v<T, bool>) {
        if (!given.isBool()) {
            why = "takes true or false";
            return false;
        }
        value = given.asBool();
        return true;
    } else if constexpr (std::is_floating_point_v<T>) {
        if (given.isNull()) {
            value = std::numeric_limits<T>::quiet_NaN();
            return true;
        }
        if (!given.isNumber()) {
            why = "takes a number";
            return false;
        }
        value = static_cast<T>(given.asNumber());
        return true;
    } else if constexpr (std::is_integral_v<T>) {
        const f64 n = given.asNumber();
        if (!given.isNumber() || n != std::floor(n) || n < static_cast<f64>(std::numeric_limits<T>::min()) ||
            n > static_cast<f64>(std::numeric_limits<T>::max())) {
            why = "takes an integer from " + std::to_string(std::numeric_limits<T>::min()) + " to " +
                  std::to_string(std::numeric_limits<T>::max());
            return false;
        }
        value = static_cast<T>(n);
        return true;
    } else if constexpr (::whiteout::models::wem::kIsOptional<T>) {
        if (given.isNull()) {
            value.reset();
            return true;
        }
        typename T::value_type held = value.value_or(typename T::value_type{});
        if (!RawFromJson(given, held, why))
            return false;
        value = held;
        return true;
    } else if constexpr (kIsVecN<T>) {
        f64 lanes[4] = {};
        if (!NumbersOf(given, kLanes<T>, lanes)) {
            why = "takes " + std::to_string(kLanes<T>) + " numbers";
            return false;
        }
        for (usize i = 0; i < kLanes<T>; ++i)
            value.data[i] = static_cast<std::remove_reference_t<decltype(value.data[i])>>(lanes[i]);
        return true;
    } else if constexpr (std::is_same_v<T, Quaternion>) {
        f64 lanes[4] = {};
        if (!NumbersOf(given, 4, lanes)) {
            why = "takes [x, y, z, w]";
            return false;
        }
        value = Quaternion{static_cast<f32>(lanes[0]), static_cast<f32>(lanes[1]), static_cast<f32>(lanes[2]),
                           static_cast<f32>(lanes[3])};
        return true;
    } else if constexpr (std::is_same_v<T, Matrix44f> || std::is_same_v<T, Matrix33f>) {
        constexpr usize n = T::rows;
        if (!given.isArray() || given.size() != n) {
            why = "takes " + std::to_string(n) + " rows of " + std::to_string(n) + " numbers";
            return false;
        }
        T out = value;
        for (usize r = 0; r < n; ++r) {
            f64 row[4] = {};
            if (!NumbersOf(given.at(r), n, row)) {
                why = "takes " + std::to_string(n) + " rows of " + std::to_string(n) + " numbers";
                return false;
            }
            for (usize c = 0; c < n; ++c)
                out.data[r][c] = static_cast<f32>(row[c]);
        }
        value = out;
        return true;
    } else if constexpr (std::is_same_v<T, ::whiteout::models::wem::Extent>) {
        if (!given.isObject()) {
            why = "takes {minimum, maximum, sphereRadius}";
            return false;
        }
        T out = value;
        for (usize i = 0; i < given.size(); ++i) {
            const json::Member& member = given.memberAt(i);
            const bool ok = member.key == "minimum"        ? RawFromJson(member.value, out.minimum, why)
                            : member.key == "maximum"      ? RawFromJson(member.value, out.maximum, why)
                            : member.key == "sphereRadius" ? RawFromJson(member.value, out.sphereRadius, why)
                                                           : (why = "has minimum, maximum and sphereRadius", false);
            if (!ok)
                return false;
        }
        value = out;
        return true;
    } else if constexpr (kIsStdArray<T> && std::is_same_v<typename T::value_type, u8>) {
        if (!given.isString() || !FromHex(given.asString(), value.data(), value.size())) {
            why = "takes " + std::to_string(value.size() * 2) + " hex digits";
            return false;
        }
        return true;
    } else if constexpr (kIsStdArray<T> && std::is_arithmetic_v<typename T::value_type>) {
        if (!given.isArray() || given.size() != value.size()) {
            why = "takes " + std::to_string(value.size()) + " numbers";
            return false;
        }
        T out = value;
        for (usize i = 0; i < out.size(); ++i)
            if (!RawFromJson(given.at(i), out[i], why))
                return false;
        value = out;
        return true;
    } else {
        why = "is read-only here";
        return false;
    }
}

// ---- The read -----------------------------------------------------------------------

class ReadVisitor;

template <class T>
json::Value ReadValue(T& value, const std::string& path, std::vector<std::string>* degrees);

/// One reflected struct's members, in `reflect()`'s order.
class ReadVisitor {
public:
    static constexpr bool kReading = false;

    ReadVisitor(const void* self, DegreesFn degrees, std::string path, std::vector<std::string>* converted)
        : self_(self), degrees_(degrees), path_(std::move(path)), converted_(converted) {}

    template <class T>
    void field(const char* name, T& value) {
        const std::string path = PathOf(name);
        json::Value out;
        if constexpr (std::is_same_v<T, f32>) {
            if (degrees_ && degrees_(self_, name)) {
                out = Number(static_cast<f64>(value) * kDegreesPerRadian);
                if (converted_)
                    converted_->push_back(path);
            } else {
                out = Number(value);
            }
        } else {
            out = ReadValue(value, path, converted_);
        }
        Put(name, std::move(out));
    }

    template <class T>
    void optional(const char* name, std::optional<T>& value) {
        if (!value) {
            Put(name, json::Value::null());
            return;
        }
        field(name, *value);
    }

    template <class T>
    void inlineList(const char* name, std::vector<T>& value) {
        field(name, value);
    }

    /// A run whose entries `reflect()` then visits field by field: an array,
    /// one object per entry (a pair's two fields each).
    template <class C>
    void count(const char* name, C& container) {
        Flush();
        runName_ = name;
        runEntry_ = kIsPair<typename C::value_type> ? 2 : 1;
        runLeft_ = container.size() * runEntry_;
        run_ = json::Value::array();
        if (!runLeft_)
            Flush();
    }

    template <class T>
    void chunk(const char* name, T& value) {
        field(name, value);
    }

    template <class Alt, class Variant>
    void chunkAlternative(const char* name, Variant& value, u32&) {
        if (!std::holds_alternative<Alt>(value)) {
            Put(name, json::Value::null());
            return;
        }
        field(name, std::get<Alt>(value));
    }

    ReadVisitor& since(u32) {
        return *this;
    }

    template <class T, class F>
    void fieldOr(const char* name, T& value, F&&) {
        field(name, value);
    }

    json::Value Finish() {
        Flush();
        json::Value out = json::Value::object();
        for (auto& [name, value] : members_)
            out.set(name, std::move(value));
        return out;
    }

private:
    std::string PathOf(const char* name) const {
        return path_.empty() ? std::string(name) : path_ + "." + name;
    }

    void Put(const char* name, json::Value value) {
        if (runLeft_) {
            if (runAt_ == 0)
                entry_ = &run_.push(json::Value::object());
            entry_->set(name, std::move(value));
            runAt_ = (runAt_ + 1) % runEntry_;
            if (--runLeft_ == 0)
                Flush();
            return;
        }
        // A name `reflect()` visits more than once (`Matrix3x2f`'s six `m`)
        // collects into an array.
        for (auto& [existing, held] : members_) {
            if (existing != name)
                continue;
            if (!IsRepeated(existing)) {
                json::Value list = json::Value::array();
                list.push(std::move(held));
                held = std::move(list);
                repeated_.push_back(existing);
            }
            held.push(std::move(value));
            return;
        }
        members_.emplace_back(name, std::move(value));
    }

    bool IsRepeated(const std::string& name) const {
        for (const std::string& r : repeated_)
            if (r == name)
                return true;
        return false;
    }

    void Flush() {
        if (runName_.empty())
            return;
        members_.emplace_back(runName_, std::move(run_));
        runName_.clear();
        runLeft_ = 0;
        runAt_ = 0;
        entry_ = nullptr;
    }

    const void* self_;
    DegreesFn degrees_;
    std::string path_;
    std::vector<std::string>* converted_;
    std::vector<std::pair<std::string, json::Value>> members_;
    std::vector<std::string> repeated_;
    std::string runName_;
    json::Value run_;
    json::Value* entry_ = nullptr;
    usize runEntry_ = 1;
    usize runLeft_ = 0;
    usize runAt_ = 0;
};

template <class T>
json::Value ReadValue(T& value, const std::string& path, std::vector<std::string>* degrees) {
    using ::whiteout::models::wem::ClassifyField;
    using ::whiteout::models::wem::FieldKind;
    constexpr FieldKind kind = ClassifyField<T>();
    if constexpr (kind == FieldKind::Enum) {
        return EnumToJson(value);
    } else if constexpr (kind == FieldKind::Bool) {
        return json::Value::boolean(value);
    } else if constexpr (kind == FieldKind::String) {
        return json::Value::string(value);
    } else if constexpr (kind == FieldKind::Vector) {
        using E = typename T::value_type;
        if constexpr (ClassifyField<E>() == FieldKind::Raw) {
            if (value.size() > kRawCap) {
                json::Value head = json::Value::array();
                for (usize i = 0; i < 16; ++i)
                    head.push(RawToJson(value[i]));
                json::Value out = json::Value::object();
                out.set("count", json::Value::number(static_cast<f64>(value.size())));
                out.set("head", std::move(head));
                return out;
            }
        }
        json::Value out = json::Value::array();
        for (usize i = 0; i < value.size(); ++i) {
            if constexpr (std::is_same_v<E, bool>)
                out.push(json::Value::boolean(value[i]));
            else
                out.push(ReadValue(value[i], path + "[" + std::to_string(i) + "]", degrees));
        }
        return out;
    } else if constexpr (kind == FieldKind::Reflected) {
        ReadVisitor visitor(&value, &DegreesOf<T>, path, degrees);
        value.reflect(visitor);
        return visitor.Finish();
    } else {
        return RawToJson(value);
    }
}

// ---- The patch ----------------------------------------------------------------------

template <class T>
bool PatchValue(T& value, const json::Value& given, const std::string& path, std::string& error);

/// One reflected struct patched by the members of one JSON object.
class PatchVisitor {
public:
    static constexpr bool kReading = false;

    PatchVisitor(const json::Value& patch, const void* self, usize size, DegreesFn degrees, std::string path,
                 std::string& error)
        : patch_(patch), lo_(static_cast<const u8*>(self)), hi_(static_cast<const u8*>(self) + size),
          degrees_(degrees), path_(std::move(path)), error_(error) {}

    template <class T>
    void field(const char* name, T& value) {
        const json::Value* given = Take(name);
        if (!given)
            return;
        if (!Inside(&value, sizeof(T))) {
            ReadOnly(name, ReadValue(value, std::string(), nullptr), *given);
            return;
        }
        const std::string path = PathOf(name);
        if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) {
            // A name visited several times reads as an array: this visit's entry.
            if (given->isArray()) {
                given = &given->at(Seen(name) - 1);
                if (given->isNull())
                    return;
            }
        }
        if constexpr (std::is_same_v<T, f32>) {
            if (degrees_ && degrees_(lo_, name)) {
                if (!given->isNumber()) {
                    Fail(path, "takes a number of degrees");
                    return;
                }
                value = static_cast<f32>(given->asNumber() / kDegreesPerRadian);
                return;
            }
        }
        PatchValue(value, *given, path, error_);
    }

    template <class T>
    void optional(const char* name, std::optional<T>& value) {
        const json::Value* given = Take(name);
        if (!given)
            return;
        if (!Inside(&value, sizeof(value))) {
            ReadOnly(name, value ? ReadValue(*value, std::string(), nullptr) : json::Value::null(), *given);
            return;
        }
        if (given->isNull()) {
            value.reset();
            return;
        }
        if (!value)
            value.emplace();
        PatchValue(*value, *given, PathOf(name), error_);
    }

    template <class T>
    void inlineList(const char* name, std::vector<T>& value) {
        field(name, value);
    }

    template <class C>
    void count(const char* name, C& container) {
        if (Take(name) && error_.empty())
            Fail(PathOf(name), "is read-only here");
        runLeft_ = container.size() * (kIsPair<typename C::value_type> ? 2 : 1);
    }

    template <class T>
    void chunk(const char* name, T& value) {
        field(name, value);
    }

    template <class Alt, class Variant>
    void chunkAlternative(const char* name, Variant& value, u32&) {
        if (!std::holds_alternative<Alt>(value)) {
            if (const json::Value* given = Take(name); given && !given->isNull())
                Fail(PathOf(name), "is absent, so there is nothing to patch");
            return;
        }
        field(name, std::get<Alt>(value));
    }

    PatchVisitor& since(u32) {
        return *this;
    }

    template <class T, class F>
    void fieldOr(const char* name, T& value, F&&) {
        field(name, value);
    }

    /// Every member of the patch was a field: false, naming the first that
    /// was not and the ones there are.
    bool Finish() {
        if (!error_.empty())
            return false;
        for (usize i = 0; i < patch_.size(); ++i) {
            const std::string& key = patch_.memberAt(i).key;
            if (std::find(names_.begin(), names_.end(), key) == names_.end()) {
                Fail(PathOf(key.c_str()), "is not a field here; the fields are " + Join(names_));
                return false;
            }
        }
        return true;
    }

private:
    std::string PathOf(const char* name) const {
        return path_.empty() ? std::string(name) : path_ + "." + name;
    }

    void Fail(const std::string& path, const std::string& why) {
        if (error_.empty())
            error_ = path + " " + why + ".";
    }

    /// The patch's member for @p name, noting the name as a field.
    const json::Value* Take(const char* name) {
        if (!error_.empty())
            return nullptr;
        // A count run's entries are visited outside the struct: not fields.
        if (runLeft_) {
            --runLeft_;
            return nullptr;
        }
        if (std::find(names_.begin(), names_.end(), name) == names_.end())
            names_.emplace_back(name);
        return patch_.find(name);
    }

    usize Seen(const char* name) {
        for (auto& [n, times] : seen_)
            if (n == name)
                return ++times;
        seen_.emplace_back(name, 1);
        return 1;
    }

    /// A value outside the struct is one `reflect()` made for the visit: a
    /// discriminator, or a derived value. It reads, and never patches.
    bool Inside(const void* at, usize size) const {
        const u8* p = static_cast<const u8*>(at);
        return p >= lo_ && p + size <= hi_;
    }

    /// The value it holds, given back as record_get read it, passes: a whole
    /// record read, changed in one field and written back.
    void ReadOnly(const char* name, const json::Value& now, const json::Value& given) {
        if (json::Write(now) != json::Write(given))
            Fail(PathOf(name), "is read-only: it says which alternative follows, or is worked out from the rest, "
                               "and changing it here would replace what follows with a default");
    }

    const json::Value& patch_;
    const u8* lo_;
    const u8* hi_;
    DegreesFn degrees_;
    std::string path_;
    std::string& error_;
    std::vector<std::string> names_;
    std::vector<std::pair<std::string, usize>> seen_;
    usize runLeft_ = 0;
};

template <class T>
bool PatchValue(T& value, const json::Value& given, const std::string& path, std::string& error) {
    using ::whiteout::models::wem::ClassifyField;
    using ::whiteout::models::wem::FieldKind;
    if (!error.empty())
        return false;
    constexpr FieldKind kind = ClassifyField<T>();
    std::string why;
    if constexpr (kind == FieldKind::Enum) {
        T out = value;
        if (!EnumFromJson(given, out, why)) {
            error = path + " " + why + ".";
            return false;
        }
        value = out;
        return true;
    } else if constexpr (kind == FieldKind::Bool) {
        if (!given.isBool()) {
            error = path + " takes true or false.";
            return false;
        }
        value = given.asBool();
        return true;
    } else if constexpr (kind == FieldKind::String) {
        if (!given.isString()) {
            error = path + " takes a string.";
            return false;
        }
        value = given.asString();
        return true;
    } else if constexpr (kind == FieldKind::Vector) {
        using E = typename T::value_type;
        if (!given.isArray()) {
            error = path + " takes an array" +
                    (given.isObject() && given.find("count") ? std::string(", whole: it was shown cut short") : "") +
                    ".";
            return false;
        }
        if constexpr (ClassifyField<E>() == FieldKind::Reflected) {
            // Entries change through the verbs that own them (a shape, a
            // source, a layer), which keep what refers to them in step.
            if (given.size() != value.size()) {
                error = path + " has " + std::to_string(value.size()) +
                        " entries; patch them in place (null leaves one as it is), and add or remove them with "
                        "the command that owns them.";
                return false;
            }
            for (usize i = 0; i < value.size(); ++i)
                if (!given.at(i).isNull() && !PatchValue(value[i], given.at(i), path + "[" + std::to_string(i) + "]",
                                                         error))
                    return false;
            return true;
        } else {
            T out(given.size());
            for (usize i = 0; i < given.size(); ++i) {
                if constexpr (std::is_same_v<E, bool>) {
                    if (!given.at(i).isBool()) {
                        error = path + "[" + std::to_string(i) + "] takes true or false.";
                        return false;
                    }
                    out[i] = given.at(i).asBool();
                } else {
                    E element{};
                    if (!PatchValue(element, given.at(i), path + "[" + std::to_string(i) + "]", error))
                        return false;
                    out[i] = std::move(element);
                }
            }
            value = std::move(out);
            return true;
        }
    } else if constexpr (kind == FieldKind::Reflected) {
        if (!given.isObject()) {
            error = path + " takes an object of its fields.";
            return false;
        }
        PatchVisitor visitor(given, &value, sizeof(T), &DegreesOf<T>, path, error);
        value.reflect(visitor);
        return visitor.Finish();
    } else {
        if (!RawFromJson(given, value, why)) {
            error = path + " " + why + ".";
            return false;
        }
        return true;
    }
}

} // namespace reflect_json

/// @p value as JSON, every field `reflect()` names. @p degrees, when given,
/// receives the paths of the angles shown in degrees.
template <class T>
json::Value JsonRead(const T& value, std::vector<std::string>* degrees = nullptr) {
    // A non-reading visitor writes nothing back, which makes the cast sound
    // (as `ReflectBytes`'s).
    return reflect_json::ReadValue(const_cast<T&>(value), std::string(), degrees);
}

/// The members @p patch names written onto @p value, and nothing else. False,
/// with @p error naming the path, at the first refusal; @p value may then be
/// partly written, so a caller patches a copy.
template <class T>
bool JsonPatch(T& value, const json::Value& patch, std::string& error) {
    error.clear();
    if (!patch.isObject()) {
        error = "fields takes an object of the record's fields.";
        return false;
    }
    return reflect_json::PatchValue(value, patch, std::string(), error);
}

} // namespace whiteout::flakes::edit::commands

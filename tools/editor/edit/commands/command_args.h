#pragma once

// ============================================================================
// A command's arguments read into the editor's types (MCP_SERVER_PLAN.md M1.2):
// numbers, vectors, rotations in Euler degrees (XYZ) or as a quaternion, and
// handles resolved through the session's table. Nothing throws: the first
// problem is kept, every later read returns its fallback, and `Failed()` turns
// it into the result the model reads.
//
// The schema has already checked shapes and ranges; this is where a handle
// names a real object, or does not.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/handle_table.h"

#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::models::wem {
class Mesh;
struct Extent;
} // namespace whiteout::models::wem

namespace whiteout::flakes::edit::commands {

class Args {
public:
    Args(const json::Value& args, const EditSession& session) : args_(args), session_(session) {}

    bool Has(std::string_view key) const {
        const json::Value* v = args_.find(key);
        return v && !v->isNull();
    }
    const json::Value* Raw(std::string_view key) const {
        return args_.find(key);
    }
    std::string String(std::string_view key, std::string fallback = {}) const;
    bool Bool(std::string_view key, bool fallback) const;
    f32 Number(std::string_view key, f32 fallback) const;
    std::optional<Vector3f> Vec3(std::string_view key);
    /// `[x, y, z]` degrees (Euler XYZ), `{"euler_deg": [..]}` or `{"quat": [x, y, z, w]}`.
    std::optional<Quaternion> Rotation(std::string_view key);

    /// A required handle of @p kind.
    u32 Handle(HandleKind kind, std::string_view key);
    std::optional<u32> OptionalHandle(HandleKind kind, std::string_view key);
    /// One handle or an array of them; a required key.
    std::vector<u32> Handles(HandleKind kind, std::string_view key);

    template <class E>
    E Enum(std::string_view key, std::initializer_list<std::pair<std::string_view, E>> table, E fallback) {
        return Enum(key, std::span<const std::pair<std::string_view, E>>(table.begin(), table.size()), fallback);
    }
    /// A command's whole table, so a name added to it is one the command reads.
    template <class E>
    E Enum(std::string_view key, std::span<const std::pair<std::string_view, E>> table, E fallback) {
        const std::string text = String(key);
        if (text.empty())
            return fallback;
        for (const auto& [name, value] : table)
            if (text == name)
                return value;
        std::string names;
        for (const auto& [name, value] : table)
            names += (names.empty() ? "" : ", ") + std::string(name);
        Fail(std::string(key) + " '" + text + "' is not one of: " + names);
        return fallback;
    }

    bool Ok() const {
        return error_.empty();
    }
    const std::string& Error() const {
        return error_;
    }
    /// Keeps the first problem only: it is the one the others follow from.
    void Fail(std::string why) {
        if (error_.empty())
            error_ = std::move(why);
    }
    CommandResult Failed() const {
        return CommandResult::Fail(error_);
    }

private:
    u32 Resolve(HandleKind kind, std::string_view key, const json::Value& value);

    const json::Value& args_;
    const EditSession& session_;
    std::string error_;
};

json::Value Vec(const Vector3f& v);
json::Value Quat(const Quaternion& q);
json::Value Str(std::string_view s);
json::Value Num(f64 n);
/// A measured number to four decimals, as `Vec` rounds each of its three.
json::Value Approx(f32 v);
/// Where @p mesh is: the extent its file stored, or the box round its points
/// where it stored none (a Reforged geoset's is all zeros).
wem::Extent MeshBox(const wem::Mesh& mesh);

} // namespace whiteout::flakes::edit::commands

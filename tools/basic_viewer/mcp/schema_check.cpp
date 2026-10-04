#include "mcp/schema_check.h"

#include <array>
#include <cmath>

namespace whiteout::flakes::mcp {

namespace {

constexpr std::array kKeywords = {
    std::string_view{"type"},     std::string_view{"properties"},
    std::string_view{"required"}, std::string_view{"enum"},
    std::string_view{"minimum"},  std::string_view{"maximum"},
    std::string_view{"minLength"}, std::string_view{"maxLength"},
    std::string_view{"items"},    std::string_view{"minItems"},
    std::string_view{"maxItems"}, std::string_view{"additionalProperties"},
    std::string_view{"oneOf"},    std::string_view{"default"},
    std::string_view{"description"}, std::string_view{"title"},
};

constexpr std::array kTypes = {
    std::string_view{"object"}, std::string_view{"array"},   std::string_view{"string"},
    std::string_view{"number"}, std::string_view{"integer"}, std::string_view{"boolean"},
    std::string_view{"null"},
};

bool Is(const json::Value& value, std::string_view type) {
    if (type == "object")
        return value.isObject();
    if (type == "array")
        return value.isArray();
    if (type == "string")
        return value.isString();
    if (type == "number")
        return value.isNumber();
    if (type == "integer")
        return value.isNumber() && std::isfinite(value.asNumber()) &&
               std::floor(value.asNumber()) == value.asNumber();
    if (type == "boolean")
        return value.isBool();
    if (type == "null")
        return value.isNull();
    return false;
}

std::string TypeList(const json::Value& type) {
    if (type.isString())
        return type.asString();
    std::string out;
    for (usize i = 0; i < type.size(); ++i) {
        if (i)
            out += i + 1 == type.size() ? " or " : ", ";
        out += type.at(i).asString();
    }
    return out;
}

bool MatchesType(const json::Value& type, const json::Value& value) {
    if (type.isString())
        return Is(value, type.asString());
    for (usize i = 0; i < type.size(); ++i)
        if (Is(value, type.at(i).asString()))
            return true;
    return false;
}

std::string KindName(const json::Value& value) {
    switch (value.kind()) {
    case json::Kind::Null:
        return "null";
    case json::Kind::Bool:
        return "a boolean";
    case json::Kind::Number:
        return "a number";
    case json::Kind::String:
        return "a string";
    case json::Kind::Array:
        return "an array";
    case json::Kind::Object:
        return "an object";
    }
    return "a value";
}

bool Equal(const json::Value& a, const json::Value& b) {
    return json::Write(a) == json::Write(b);
}

std::optional<SchemaError> Validate(const json::Value& schema, const json::Value& value, const std::string& path);

std::optional<SchemaError> ValidateOneOf(const json::Value& branches, const json::Value& value, const std::string& path) {
    usize matched = 0;
    std::optional<SchemaError> closest;
    usize closestScore = 0;
    for (usize i = 0; i < branches.size(); ++i) {
        const json::Value& branch = branches.at(i);
        std::optional<SchemaError> error = Validate(branch, value, path);
        if (!error) {
            ++matched;
            continue;
        }
        // The branch whose required members the value carries most of is the
        // shape the caller was reaching for, so its error teaches best.
        usize score = 1;
        const json::Value& required = branch.arrayOf("required");
        for (usize r = 0; r < required.size(); ++r)
            if (value.find(required.at(r).asString()))
                score += 2;
        if (!closest || score > closestScore) {
            closest = std::move(error);
            closestScore = score;
        }
    }
    if (matched == 1)
        return std::nullopt;
    if (matched > 1)
        return SchemaError{path, "matches more than one of the allowed shapes; give only the members of one"};
    return closest;
}

std::optional<SchemaError> Validate(const json::Value& schema, const json::Value& value, const std::string& path) {
    if (!schema.isObject())
        return std::nullopt;
    if (const json::Value* type = schema.find("type"); type && !MatchesType(*type, value))
        return SchemaError{path, "expected " + TypeList(*type) + ", got " + KindName(value) + " (" + Excerpt(value) + ")"};

    if (const json::Value* allowed = schema.find("enum")) {
        bool found = false;
        for (usize i = 0; i < allowed->size() && !found; ++i)
            found = Equal(allowed->at(i), value);
        if (!found) {
            std::string list;
            for (usize i = 0; i < allowed->size(); ++i)
                list += (i ? ", " : "") + Excerpt(allowed->at(i), 40);
            return SchemaError{path, Excerpt(value) + " is not one of: " + list};
        }
    }

    if (value.isNumber()) {
        const f64 n = value.asNumber();
        const json::Value* lo = schema.find("minimum");
        const json::Value* hi = schema.find("maximum");
        if ((lo && n < lo->asNumber()) || (hi && n > hi->asNumber())) {
            std::string range = lo && hi ? json::FormatNumber(lo->asNumber()) + " to " + json::FormatNumber(hi->asNumber())
                                : lo ? "at least " + json::FormatNumber(lo->asNumber())
                                     : "at most " + json::FormatNumber(hi->asNumber());
            return SchemaError{path, json::FormatNumber(n) + " is out of range; expected " + range};
        }
    }

    if (value.isString()) {
        const usize length = value.asString().size();
        if (const json::Value* lo = schema.find("minLength"); lo && length < lo->asU32())
            return SchemaError{path, "is " + std::to_string(length) + " bytes long; at least " +
                                         std::to_string(lo->asU32()) + " expected"};
        if (const json::Value* hi = schema.find("maxLength"); hi && length > hi->asU32())
            return SchemaError{path, "is " + std::to_string(length) + " bytes long; at most " +
                                         std::to_string(hi->asU32()) + " allowed"};
    }

    if (value.isArray()) {
        if (const json::Value* lo = schema.find("minItems"); lo && value.size() < lo->asU32())
            return SchemaError{path, "has " + std::to_string(value.size()) + " items; at least " +
                                         std::to_string(lo->asU32()) + " expected"};
        if (const json::Value* hi = schema.find("maxItems"); hi && value.size() > hi->asU32())
            return SchemaError{path, "has " + std::to_string(value.size()) + " items; at most " +
                                         std::to_string(hi->asU32()) + " allowed"};
        if (const json::Value* items = schema.find("items"))
            for (usize i = 0; i < value.size(); ++i)
                if (auto error = Validate(*items, value.at(i), path + "[" + std::to_string(i) + "]"))
                    return error;
    }

    if (value.isObject()) {
        const json::Value* properties = schema.find("properties");
        const json::Value& required = schema.arrayOf("required");
        for (usize i = 0; i < required.size(); ++i) {
            const std::string& key = required.at(i).asString();
            if (!value.find(key))
                return SchemaError{path + "." + key, "is required and missing"};
        }
        const json::Value* additional = schema.find("additionalProperties");
        for (usize i = 0; i < value.size(); ++i) {
            const json::Member& member = value.memberAt(i);
            const json::Value* sub = properties ? properties->find(member.key) : nullptr;
            const std::string memberPath = path + "." + member.key;
            if (sub) {
                if (auto error = Validate(*sub, member.value, memberPath))
                    return error;
            } else if (additional && additional->isBool() && !additional->asBool()) {
                std::string known;
                for (usize p = 0; properties && p < properties->size(); ++p)
                    known += (p ? ", " : "") + properties->memberAt(p).key;
                return SchemaError{memberPath, "is not a known member; known: " + known};
            } else if (additional && additional->isObject()) {
                if (auto error = Validate(*additional, member.value, memberPath))
                    return error;
            }
        }
    }

    if (const json::Value* branches = schema.find("oneOf"))
        return ValidateOneOf(*branches, value, path);
    return std::nullopt;
}

std::string CheckSubset(const json::Value& schema, const std::string& path) {
    if (!schema.isObject())
        return path + ": a schema must be an object";
    for (usize i = 0; i < schema.size(); ++i) {
        const json::Member& member = schema.memberAt(i);
        bool known = false;
        for (std::string_view keyword : kKeywords)
            known |= member.key == keyword;
        if (!known)
            return path + ": keyword '" + member.key + "' is outside the checker's subset";
    }
    if (const json::Value* type = schema.find("type")) {
        const auto check = [&](const json::Value& t) {
            for (std::string_view name : kTypes)
                if (t.asString() == name)
                    return true;
            return false;
        };
        if (type->isString() ? !check(*type) : !type->isArray())
            return path + ": unknown type " + Excerpt(*type);
        for (usize i = 0; type->isArray() && i < type->size(); ++i)
            if (!check(type->at(i)))
                return path + ": unknown type " + Excerpt(type->at(i));
    }
    if (const json::Value* properties = schema.find("properties")) {
        if (!properties->isObject())
            return path + ": properties must be an object";
        for (usize i = 0; i < properties->size(); ++i)
            if (std::string error = CheckSubset(properties->memberAt(i).value, path + "." + properties->memberAt(i).key);
                !error.empty())
                return error;
    }
    if (const json::Value* items = schema.find("items"))
        if (std::string error = CheckSubset(*items, path + "[]"); !error.empty())
            return error;
    if (const json::Value* additional = schema.find("additionalProperties"); additional && !additional->isBool())
        if (std::string error = CheckSubset(*additional, path + ".*"); !error.empty())
            return error;
    if (const json::Value* branches = schema.find("oneOf")) {
        if (!branches->isArray() || branches->size() == 0)
            return path + ": oneOf must be a non-empty array";
        for (usize i = 0; i < branches->size(); ++i) {
            if (!branches->at(i).find("type"))
                return path + ": every oneOf branch states its type";
            if (std::string error = CheckSubset(branches->at(i), path + "|" + std::to_string(i)); !error.empty())
                return error;
        }
    }
    return {};
}

} // namespace

std::optional<SchemaError> ValidateAgainst(const json::Value& schema, const json::Value& value) {
    return Validate(schema, value, "args");
}

std::string CheckSchemaSubset(const json::Value& schema) {
    return CheckSubset(schema, "schema");
}

std::string Excerpt(const json::Value& value, usize limit) {
    std::string text = json::Write(value);
    if (text.size() > limit) {
        text.resize(limit);
        text += "...";
    }
    return text;
}

} // namespace whiteout::flakes::mcp

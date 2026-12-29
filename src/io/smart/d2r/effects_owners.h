#pragma once

// Whose an effect of Diablo II Resurrected is: the skill, the monster or the class
// that uses it, by the game's tables and else by its name.

#include "io/smart/d2r/d2r_part.h"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io::d2r::smart {

struct Owner {
    enum class Kind { Skill, Class, Unit };
    Kind kind = Kind::Unit;
    std::string name; ///< The unit, or the class.
    std::string tab;  ///< Of the class's skills.
    std::string skill;

    bool operator==(const Owner&) const = default;
};

class Owners {
public:
    Owners(const Records& records, const Units& units, std::span<const Skill> skills);

    /// @brief Who the tables say uses the missile drawn as @p unit; the first is the
    ///        one it is best known for.
    std::span<const Owner> OfMissile(const std::string& unit) const {
        return Of(missiles_, unit);
    }
    std::span<const Owner> OfOverlay(const std::string& name) const {
        return Of(overlays_, name);
    }
    /// @brief Whose name is in @p text, the longest first.
    /// @param cls Only of that class, unless empty.
    std::optional<Owner> InName(std::string_view text, std::string_view cls = {}) const;
    /// @brief The folders for what is @p owner's.
    Strings LevelsOf(const Owner& owner) const;
    /// @brief The missiles of the tables that are drawn as @p unit.
    std::span<const std::string> MissilesOf(const std::string& unit) const;

private:
    using ByName = std::unordered_map<std::string, std::vector<Owner>>;
    static std::span<const Owner> Of(const ByName& all, const std::string& name) {
        const auto it = all.find(name);
        return it == all.end() ? std::span<const Owner>() : it->second;
    }
    void ReadTables(const Records& records, std::span<const Skill> skills);
    void ReadNames(std::span<const Skill> skills);

    const Units& units_;
    ByName missiles_, overlays_;
    std::unordered_map<std::string, Strings> drawnAs_;    ///< The missiles by their unit.
    std::vector<std::pair<std::string, Owner>> names_;    ///< Folded.
    std::unordered_map<std::string, std::string> tabs_;   ///< Of the units the skills call.
};

} // namespace whiteout::flakes::io::d2r::smart

#pragma once

// ============================================================================
// StarCraft II and Heroes of the Storm light rigs, as the game's GameData
// spells them: the CLight records of `lightdata.xml`.
//
// A record's values are layered, lowest first (sc2.i64 4.8):
//
//   1. the time-of-day entry's constructor (0x101577950): every colour,
//      multiplier, direction and Param zero; AmbientEnvironmentMultiplier 1,
//      OperatorHDR 1, DirectionalLightShadows 1, CorrectGamma 0;
//   2. the catalog's <SLightInfo>, which holds the game-wide defaults (the Key
//      light's 0.8, HDRExposure 2.35, …): Heroes' DefaultLight names no Key
//      ColorMultiplier and lights at 0.8;
//   3. the class default (<CLight default="1">), then the parent chain, root
//      first; a record with no parent= has the class default as its parent;
//   4. the record's own definitions, in mod load order. A later mod naming the
//      same id edits it field by field (heroesdata.stormmod's DefaultLight).
//
// A record holds one entry per time of day it states; all but a few hold one.
// A field is written as a child element
// (`<Color value="r,g,b"/>`, or `X= Y= Z=` for some components) or as an
// attribute of its parent element (`<DirectionalLight index="Fill" Color=…/>`).
//
// No shipped rig writes CorrectGamma (161 files over both games), so every one
// shades with it off.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;

struct Sc2DirectionalLight {
    Vector3f color{0.0f, 0.0f, 0.0f};
    f32 colorMultiplier = 0.0f;
    Vector3f specularColor{0.0f, 0.0f, 0.0f};
    f32 specColorMultiplier = 0.0f;
    /// The direction the light travels, z-up.
    Vector3f direction{0.0f, 0.0f, 0.0f};
};

/// One CLight's time-of-day entry, resolved through every layer.
struct Sc2LightInfo {
    Vector3f ambientColor{0.0f, 0.0f, 0.0f};
    f32 ambientEnvironmentMultiplier = 1.0f;
    /// CLight-level, not per time of day. Empty on every rig the viewer uses.
    std::string ambientEnvironmentMap;
    u8 operatorHdr = 1;
    bool terrainUseBackLight = false;
    bool directionalLightShadows = true;
    bool correctGamma = false;
    /// The grading's flag; its numbers are the `Colorization…` params.
    bool colorize = false;
    /// The AO's second set of samples (the `AODetail…` params).
    bool separateDetailSsao = false;
    Sc2DirectionalLight key, fill, back;
    /// <Param index="Name" value="v"/>, by name (HDRExposure, HDRWhitePoint, …).
    std::unordered_map<std::string, f32> params;

    f32 Param(std::string_view name, f32 fallback = 0.0f) const;
};

/// Every CLight of the files added, for resolving by id.
class Sc2LightCatalog {
public:
    /// One lightdata.xml, in mod load order.
    void Add(std::string_view xml);

    /// Entry @p entry of @p id; one the record does not have is its defaults.
    std::optional<Sc2LightInfo> Resolve(std::string_view id, u32 entry = 0) const;

    /// When each entry of @p id holds, in seconds since midnight.
    std::vector<i32> Times(std::string_view id) const;

    /// Of Tilesets, those that change over the day: more than one entry.
    std::vector<std::string> Daily() const;

    /// The ids the editor files under LightGroup:Tilesets, the lights a map
    /// is lit by, sorted.
    std::vector<std::string> Tilesets() const;

    /// The ids under LightGroup:Portraits…, the lights of the portraits, sorted.
    std::vector<std::string> Portraits() const;

    bool Has(std::string_view id) const;

    bool Empty() const noexcept {
        return records_.empty();
    }

private:
    /// A definition's body for one entry (its head tag's attributes and its
    /// children), or a CLight-level one, which every entry takes.
    struct Body {
        static constexpr i32 kEveryEntry = -1;
        i32 entry = kEveryEntry;
        std::string attrs;
        std::string children;
    };
    struct Record {
        std::string parent;
        bool isDefault = false;
        bool tileset = false;
        bool portrait = false;
        std::vector<Body> bodies; ///< in the order they were read
    };
    std::vector<std::string> Filed(bool Record::*group) const;
    /// @p id and what it inherits, root first.
    std::vector<const Record*> Chain(const std::string& id) const;

    std::vector<std::pair<std::string, std::string>> base_; ///< <SLightInfo> bodies
    std::unordered_map<std::string, Record> records_;
    std::string defaultId_;
};

/// The base mods' lightdata.xml through @p provider, in load order: StarCraft
/// II's core, liberty, swarm and void when @p heroes is false, Heroes' core,
/// heroesdata and the battleground mods when it is true. Empty when the
/// install has neither.
Sc2LightCatalog ReadSc2LightCatalog(IContentProvider& provider, bool heroes);

} // namespace whiteout::flakes::io

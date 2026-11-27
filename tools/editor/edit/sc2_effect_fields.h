#pragma once

// ============================================================================
// StarCraft II effects' form rules (EDIT_MODE_SC2_EFFECTS_DESIGN.md §8.2, §9.1,
// §17): Mid as a toggle, which record wave group drives which field, and the
// form's rows -- every reflected field of the three payloads once, in the Art
// Tools' rollouts, with when it shows and the unit it shows in. One table each,
// so the form, the gizmos and the commands read them alike. Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/emitters.h>

#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class EditSession;

/// The mid time the Art Tools write for a Mid left up, which the runtime reads
/// as mid equal to end: any time past `kMidOffAbove` (§8.2).
inline constexpr f32 kMidOff = 0.996f;
inline constexpr f32 kMidOffAbove = 0.9959f;

inline bool MidIsOff(f32 midTime) {
    return midTime > kMidOffAbove;
}

/// The mid times a lane had before Mid went off, for the session: On gives
/// one back. Keyed by node and lane; never written to the document.
struct Sc2MidMemory {
    std::map<std::pair<u32, u32>, f32> last;
};

/// Mid turned @p on for @p node's lane @p lane, whose mid time is @p midTime:
/// Off writes `kMidOff` and keeps what stood in @p session's memory; On gives
/// back what the lane last had, or 0.5.
f32 ToggleMid(EditSession& session, u32 node, u32 lane, f32 midTime, bool on);
f32 ToggleMid(Sc2MidMemory& memory, u32 node, u32 lane, f32 midTime, bool on);

/// A mid time a drag of a Mid that is on lands at: no further than
/// `kMidOffAbove`, so it stays on.
inline f32 MidOnTime(f32 midTime) {
    return midTime < 0.0f ? 0.0f : midTime > kMidOffAbove ? kMidOffAbove : midTime;
}

/// One wave-capable field and the record's variation group that drives it
/// (§9.1). The particle record names its first two groups the other way round:
/// `pitch` drives yaw. `color` is never sampled.
template <class Payload>
struct Sc2WaveTarget {
    const char* field;
    wem::Sc2Variation Payload::*group;
};
std::span<const Sc2WaveTarget<wem::Sc2ParticleEmitterPayload>> Sc2ParticleWaveTargets();
std::span<const Sc2WaveTarget<wem::Sc2RibbonEmitterPayload>> Sc2RibbonWaveTargets();

// ---- The form (§17) ----------------------------------------------------------

/// The Art Tools' rollouts, in their order. `Header` is the material row above
/// them; `Advanced` shows under the form's *Advanced* only.
enum class Sc2Rollout : u8 {
    Header,
    Emission,
    PerElement,
    Misc,
    Physics,
    Noise,
    Collision,
    Forcefield,
    ScreenSpace,
    Curve,
    Advanced,
    Count,
};

/// How a row draws. `Field` draws by the reflected type; the others say what
/// the type alone cannot.
enum class Sc2RowKind : u8 {
    Field,
    /// A variation group: a wave chip beside the row it drives (`drives`).
    Wave,
    /// A mid time: a Mid toggle, then the time while it is on (`lane`).
    Mid,
    /// A hold time, shown while its lane's Mid is on.
    Hold,
    /// A word of named bits.
    Bits,
    /// A node index naming another effect, or a bone.
    Link,
    Material,
    /// A list with its own editor: mesh sources, spline points, models.
    List,
    /// The force pair the export derives (L6), shown and not edited.
    Derived,
    /// The two force channel words: the Local one draws both as the Art Tools'
    /// grid, with the model's fields that push the system (`BuildSc2Forces`).
    Forces,
    /// Kept for an older file and never drawn.
    Retired,
};

/// What a row shows in, over what it holds.
enum class Sc2Unit : u8 {
    Plain,
    /// Radians in the record, degrees on the screen: the spreads.
    Degrees,
};

template <class Payload>
struct Sc2FormRow {
    const char* field;
    const char* key;
    Sc2Rollout rollout;
    Sc2RowKind kind = Sc2RowKind::Field;
    /// The sub-heading it sits under within its rollout, or none.
    const char* group = nullptr;
    /// A `Wave`'s field, a `Mid`'s or `Hold`'s lane curve.
    const char* drives = nullptr;
    /// A `Mid`'s or `Hold`'s lane: size 0, colour 1, alpha 2, rotation 3.
    u32 lane = 0;
    Sc2Unit unit = Sc2Unit::Plain;
    /// The runtime never reads it: shown under *Advanced*, marked so.
    bool neverRead = false;
    /// Whether the payload's choices make it mean something; null for always.
    bool (*shown)(const Payload&) = nullptr;
};

std::span<const Sc2FormRow<wem::Sc2ParticleEmitterPayload>> Sc2ParticleRows();
/// A trail's rows. A spline ribbon reads @ref Sc2SplineUnread's as never read.
std::span<const Sc2FormRow<wem::Sc2RibbonEmitterPayload>> Sc2RibbonRows();
std::span<const Sc2FormRow<wem::Sc2RibbonSplinePoint>> Sc2SplinePointRows();
/// The ribbon fields a spline ribbon never reads (§13.4): twist and its mid,
/// drag, Active, the inherited velocity.
bool Sc2SplineUnread(std::string_view field);

/// Whether @p row shows for @p payload: its choices allow it, and a never-read
/// row only under *Advanced*.
template <class Payload>
bool Sc2RowShown(const Sc2FormRow<Payload>& row, const Payload& payload) {
    return !row.shown || row.shown(payload);
}

/// The rollout's catalog key.
const char* Sc2RolloutKey(Sc2Rollout rollout);

// ---- Units ----------------------------------------------------------------------

inline constexpr f32 kRadToDeg = 57.29577951308232f;
inline f32 ToShown(Sc2Unit unit, f32 stored) {
    return unit == Sc2Unit::Degrees ? stored * kRadToDeg : stored;
}
inline f32 ToStored(Sc2Unit unit, f32 shown) {
    return unit == Sc2Unit::Degrees ? shown / kRadToDeg : shown;
}
/// An alpha or colour channel's byte, as the Art Tools show it.
inline f32 ToByte(f32 unit) {
    return unit * 255.0f;
}
inline f32 FromByte(f32 byte) {
    return byte / 255.0f;
}

// ---- Reflection by name ------------------------------------------------------------

/// The payload's field named @p name, if it is a @p T; null otherwise. Through
/// the payload's own `reflect`, so a row names the field the file names.
template <class T>
class Sc2FieldFinder {
public:
    explicit Sc2FieldFinder(std::string_view name) : name_(name) {}
    template <class U>
    void field(const char* name, U& value) {
        if constexpr (std::is_same_v<U, T>)
            if (!found && name_ == name)
                found = &value;
    }
    template <class U, class F>
    void fieldOr(const char* name, U& value, F&&) {
        field(name, value);
    }
    template <class U>
    void optional(const char*, std::optional<U>&) {}
    template <class U>
    void inlineList(const char*, std::vector<U>&) {}
    Sc2FieldFinder& since(u32) {
        return *this;
    }
    T* found = nullptr;

private:
    std::string_view name_;
};

template <class T, class Payload>
T* Sc2Field(Payload& payload, std::string_view name) {
    Sc2FieldFinder<T> finder(name);
    payload.reflect(finder);
    return finder.found;
}

/// Every name a payload reflects, in its order.
class Sc2FieldNames {
public:
    template <class U>
    void field(const char* name, U&) {
        names.push_back(name);
    }
    template <class U, class F>
    void fieldOr(const char* name, U& value, F&&) {
        field(name, value);
    }
    template <class U>
    void optional(const char* name, std::optional<U>&) {
        names.push_back(name);
    }
    template <class U>
    void inlineList(const char* name, std::vector<U>&) {
        names.push_back(name);
    }
    Sc2FieldNames& since(u32) {
        return *this;
    }
    std::vector<std::string_view> names;
};

} // namespace whiteout::flakes::edit

#pragma once

// A force field's values as the forms show them (EDIT_MODE_PHYSICS_REDESIGN.md
// §25): the channels' bits and names, the kinds' and volumes' names, the Art
// Tools' World profiles and their shape spinner. physics_forces.h hands this
// on; a form that only shows a field includes this alone.

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/fields.h>

#include <array>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The first World channel's bit: Local 1-16 are bits 0-15, World 1-8 16-23.
inline constexpr u32 kFirstWorldChannel = 16;
inline constexpr u32 kLocalChannels = 16;
inline constexpr u32 kWorldChannels = 8;
/// What a new body starts on (§25.2): Local 1, World Wind and World Explosion,
/// so the model's first field and the Test's wind and blast reach it.
inline constexpr u32 kNewBodyChannels = 0x1u | (0x3u << kFirstWorldChannel);
/// The World channels the Test's wind and blast push on by default.
inline constexpr u32 kWindChannel = 0;
inline constexpr u32 kExplosionChannel = 1;

/// World channel @p index's name key (0 Wind ... 7 Trees): the plug-in's order,
/// which the census of shipped art bears out.
inline const char* WorldChannelKey(u32 index) {
    static constexpr std::array<const char*, kWorldChannels> kKeys = {
        "physics.channel.wind",     "physics.channel.explosion", "physics.channel.energy", "physics.channel.blood",
        "physics.channel.magnetic", "physics.channel.grass",     "physics.channel.brush",  "physics.channel.trees",
    };
    return index < kKeys.size() ? kKeys[index] : "physics.channel.wind";
}

inline const char* ForceKindKey(wem::ForceKind kind) {
    switch (kind) {
    case wem::ForceKind::Directional:
        return "physics.force.directional";
    case wem::ForceKind::Radial:
        return "physics.force.radial";
    case wem::ForceKind::Drag:
        return "physics.force.drag";
    default:
        return "physics.force.vortex";
    }
}

inline const char* ForceVolumeKey(wem::ForceVolume volume) {
    switch (volume) {
    case wem::ForceVolume::Sphere:
        return "physics.volume.sphere";
    case wem::ForceVolume::Cylinder:
        return "physics.volume.cylinder";
    case wem::ForceVolume::Box:
        return "physics.volume.box";
    case wem::ForceVolume::Hemisphere:
        return "physics.volume.hemisphere";
    default:
        return "physics.volume.cone";
    }
}

/// The Art Tools' World profiles (`g_forceFieldWorldProfiles`): a preset of
/// World channels, named by its catalog key.
struct WorldProfile {
    const char* key;
    u32 channels;
};
inline constexpr std::array<WorldProfile, 9> kWorldProfiles = {{
    {"physics.channel.wind", 0x00C10000u},
    {"physics.channel.explosion", 0x005B0000u},
    {"physics.profile.big_explosion", 0x00FB0000u},
    {"physics.channel.energy", 0x00040000u},
    {"physics.profile.energy_explosion", 0x00060000u},
    {"physics.channel.blood", 0x00080000u},
    {"physics.channel.grass", 0x00600000u},
    {"physics.channel.brush", 0x00400000u},
    {"physics.channel.magnetic", 0x00120000u},
}};
/// The profile whose World channels @p channels holds exactly, or -1 (Custom).
inline i32 WorldProfileOf(u32 channels) {
    for (u32 i = 0; i < kWorldProfiles.size(); ++i)
        if ((channels & 0xFFFF0000u) == kWorldProfiles[i].channels)
            return static_cast<i32>(i);
    return -1;
}
/// @p channels with profile @p index's World channels, its Local ones kept.
inline u32 WithWorldProfile(u32 channels, u32 index) {
    return index < kWorldProfiles.size() ? (channels & 0xFFFFu) | kWorldProfiles[index].channels : channels;
}

/// A cone's opening, radians from its axis: its height is the cosine.
f32 ConeAngle(const wem::ForceFieldPayload& field);
void SetConeAngle(wem::ForceFieldPayload& field, f32 radians);
/// @p field made @p volume as the Art Tools' shape buttons make it: Max keeps
/// a height and a cone's angle in one spinner, which the export halves as a
/// height and takes the cosine of as an angle, so the number carries across.
void SetForceVolume(wem::ForceFieldPayload& field, wem::ForceVolume volume);

} // namespace whiteout::flakes::edit

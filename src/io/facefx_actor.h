#pragma once

#include "whiteout/flakes/types.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;

/// A FaceFX actor as far as Warcraft III binds a model by it: its name and its
/// reference bones, spelled as the archive stores them.
struct FaceFxActor {
    std::string name;
    std::vector<std::string> bones;
};

/// Reads a `.facefx` / `.facefx_ingame` actor up to the end of its bone list
/// (FACEFX_ACTOR_FORMAT.md). Nothing for a file that is not a
/// little-endian archive of the layout the game's SDK writes: a caller that
/// gets nothing knows nothing about the actor's bones.
std::optional<FaceFxActor> ReadFaceFxActor(std::span<const u8> bytes);

/// The model bone the game looks @p actorBone up as (`CreateActorInternal`):
/// cut through its last `:`, and three rig names replaced by the engine's.
std::string WarcraftFaceFxBoneName(std::string_view actorBone);

/// The files the game may open for a model's stored actor path, in the order
/// its asset table lists the two extensions.
std::vector<std::string> FaceFxActorPaths(std::string_view storedPath);

/// The model bones the actor at @p storedPath binds, read through
/// @p provider. Nothing when no candidate opens, or the one that does is not
/// read.
std::optional<std::vector<std::string>> WarcraftFaceFxBones(IContentProvider& provider,
                                                            std::string_view storedPath);

} // namespace whiteout::flakes::io

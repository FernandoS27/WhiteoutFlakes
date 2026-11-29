#pragma once

// ============================================================================
// Animation mirrored across a plane: the editor's one rule for it. A node
// paired by the Skin workspace's rule lands on its pair's channel of the same
// kind, reflected if it is a translation or a rotation; a node on the plane
// lands on itself, reflected; a node with no mirror, or whose pair has no
// such channel, stays where it is, as it was. Anim Layers plays a mirrored
// bar through it, and the Scene Merger mirrors a donor's clip through it.
// ============================================================================

#include "edit/anim_entries.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// What reflecting a channel's value does.
enum Reflect : u8 { kKeep, kTranslation, kRotation };

/// Per channel of @p model (by table index), the channel its value lands on
/// when mirrored, and what the landing does to it. @p frames, when given,
/// receives each reflected channel's `MirrorKeyFrame`: an explicit rig's.
void MirrorChannels(const wem::Model& model, wem::skinning::MirrorAxis axis, std::vector<u32>& to,
                    std::vector<u8>& reflect, std::vector<std::optional<wem::Transform>>* frames = nullptr);

/// @p value, one element, reflected as @p reflect says, then brought through
/// @p frame. A Hermite tangent is a derivative, which the frame's translation
/// does not reach: @p affine false.
std::vector<u8> ReflectedValue(u8 reflect, wem::skinning::MirrorAxis axis, const std::vector<u8>& value,
                               const std::optional<wem::Transform>& frame = std::nullopt, bool affine = true);

/// Declares, for every translation, rotation and scale channel of a paired
/// node, the same channel on its pair when the pair has none, so a mirrored
/// clip has somewhere to land. Returns how many were declared.
u32 DeclareMirrorPairs(wem::Model& model, wem::skinning::MirrorAxis axis);

/// @p clip's motion on the other side: every sub-track moved onto the channel
/// it lands on, every slot of every key reflected — a Hermite or Bezier
/// tangent too, a reflection being linear. Detaches an animation first; the
/// events stay.
AnimEdit MirrorClip(wem::Document& document, u32 model, u32 clip, wem::skinning::MirrorAxis axis);

/// @p clips mirrored as one entry, with the pairs they land on declared first:
/// the channels that adds are the entry's too, and go on undo.
AnimEdit MirrorClips(wem::Document& document, u32 model, std::span<const u32> clips,
                     wem::skinning::MirrorAxis axis);

} // namespace whiteout::flakes::edit

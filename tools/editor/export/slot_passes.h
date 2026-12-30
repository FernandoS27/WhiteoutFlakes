#pragma once

// ============================================================================
// Slots an export adds so that one section can be drawn in more than one pass:
// a StarCraft II composite's sections (`sc2_passes.h`), or the two layers a
// smooth flipbook fades between (`smooth_flipbook.h`). The sections themselves
// are written once per pass by the conversion
// (`io::MdxExportOptions::slotPasses`).
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/document.h>

#include <functional>
#include <map>
#include <optional>
#include <vector>

namespace whiteout::flakes {

/// A section's slot to the slots it is drawn with, first to last.
using SlotPasses = std::map<u32, std::vector<u32>>;

/// Copies the material channels of slot @p from onto slot @p to, with their
/// keys. @p adapt changes a copy's target, or refuses it by returning false.
void CloneSlotChannels(::whiteout::models::wem::Document& document, u32 mi, u32 from, u32 to,
                       const std::function<bool(::whiteout::models::wem::TrackTarget&)>& adapt);

/// A new slot of @p model wearing what @p like does in every set.
u32 AddSlotLike(::whiteout::models::wem::Model& model, u32 like, const char* what);

/// The look the `.mdx` draws @p slot in: the default, the one the derive keeps
/// along with the tracks that name it.
u32 DrawnLook(const ::whiteout::models::wem::ProfileMaterialSet& set, u32 slot);

/// The material @p slot draws in the `.mdx`: its default look's. An MDX has no
/// look table and the derive keeps that look alone, so a change to it breaks
/// no other look's in the file (Diablo III binds a variant per look).
std::optional<u32> DrawnMaterial(const ::whiteout::models::wem::ProfileMaterialSet& set, u32 slot);

} // namespace whiteout::flakes

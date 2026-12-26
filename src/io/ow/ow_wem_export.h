#pragma once

// ============================================================================
// Overwatch to WEM: what the viewer draws of a hero, an entity or a model, as
// one Generic document, built from the adapter as d4_wem_export.h builds an
// actor.
//
// - Space: the renderer's, +X forward and +Z up, which is WEM's canonical one,
//   restated from metres by the profile's factor.
// - Nodes: the root, one a bone, named by hash, since no names ship, and for
//   each thing carried that shows the node it hangs on and its bones.
// - Geometry: each geoset that shows, at bind, up to four normalised
//   influences. Tangents go as stored: the game's bitangent is WEM's.
// - Materials: Generic PBR naming the game's own maps, which say other things
//   than their slots do. ow_wem_maps.h has the marks a section carries for that
//   and makes the maps the slots ask for.
// - Animation: every sequence, its rest first, sampled from the adapter's own
//   pose at kOwExportFps. A cloth's bones follow the bones that hold it, or,
//   when asked, the simulation the viewer runs.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>

#include <vector>

namespace whiteout::models::wem {
class Diagnostics;
}

namespace whiteout::flakes::io::adapter_export {
struct Sampling;
}

namespace whiteout::flakes::io {

class OwModelAdapter;

/// The rate each sequence is sampled at, as Diablo IV's.
inline constexpr u32 kOwExportFps = 30;

/// @brief @p adapter as it is drawn now, into @p out, its clips as @p sampling
///        asks (adapter_wem_export.h). False, with the reason in
///        @p diagnostics, when it shows nothing.
bool ExportOwToWem(OwModelAdapter& adapter, const adapter_export::Sampling& sampling,
                   ::whiteout::models::wem::Document& out, ::whiteout::models::wem::Diagnostics& diagnostics);

/// @brief The first of @p clips, the one @p adapter rests in, named `Stand`: the
///        game names none, and it is the only one that is known for what it is.
void NameOwRest(const OwModelAdapter& adapter, std::vector<::whiteout::models::wem::Clip>& clips);

} // namespace whiteout::flakes::io

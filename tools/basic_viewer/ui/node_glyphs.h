#pragma once

// ============================================================================
// The node kinds as flat drawings: the symbol the viewport draws for a kind with
// no body (a light, an event, most emitters), and an icon per kind for a list
// of nodes (EDIT_MODE_DESIGN.md §5.2, §11.8).
//
// One file for both, so a row in Select from List and the marker it names
// cannot drift apart: a light's icon IS its marker, drawn smaller. A bone, a
// helper, an attachment, a collider, a camera, a PopcornFX emitter's burst, a
// particle emitter 1's spray and a FaceFX actor's face are 3D bodies in the
// viewport, and their icons are those bodies seen flat; every other emitter is
// its family's symbol.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/node.h>

#include <imgui.h>

#include <string_view>

namespace whiteout::flakes::ui {

/// The viewport symbol of @p kind's family at @p at, with @p size the marker's
/// half-width. An emitter's fan springs FROM @p at, the point it emits from.
/// Nothing for a bone, a helper, an attachment, a collider or a camera, whose
/// marker is only ever a body.
void DrawNodeSymbol(ImDrawList* dl, ::whiteout::models::wem::NodeKind kind, ImVec2 at, f32 size,
                    ImU32 col);

/// The same for one node, which says more than its kind: which light it is,
/// and what a Warcraft III event plays — its name's code (`EventCue`).
void DrawNodeSymbol(ImDrawList* dl, const ::whiteout::models::wem::Node& node, ImVec2 at, f32 size,
                    ImU32 col);

/// What a Warcraft III event object plays, which is the first three letters
/// of its name: a sound (`SND`), a splat on the ground (`SPL`, and `UBR` for an
/// ubersplat), a footprint (`FPT`) or a spawned model (`SPN`).
enum class EventCue : u8 { Other, Sound, Splat, Footprint, Spawn };

EventCue EventCueOf(std::string_view name);

/// @p kind as an icon centred in a square of side @p side.
void DrawNodeIcon(ImDrawList* dl, ::whiteout::models::wem::NodeKind kind, ImVec2 centre, f32 side,
                  ImU32 col);

} // namespace whiteout::flakes::ui

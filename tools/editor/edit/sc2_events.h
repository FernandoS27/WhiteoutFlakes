#pragma once

// ============================================================================
// StarCraft II's and Heroes' event objects as the editor offers them. An event
// object is a node whose keys fire one of the engine's events with one option
// string (`wem::EventPayload::sc2Event`, `sc2Option`), as the Art Tools'
// `SC2Event` helper is: every shipped event fires from a leaf bone named after
// its event, `Evt_Sound 01`.
//
// Device-free.
// ============================================================================

#include "edit/node_edits.h"
#include "io/sc2/sc2_event_options.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

/// The event a new StarCraft II event object fires.
inline constexpr const char* kSc2DefaultEvent = "Evt_Sound";

/// The events @p profile's game offers an artist, in its engine's order: all
/// it knows but the end marker, which the export writes into every animation,
/// `Evt_AtRest`, which does nothing, and `Evt_ModelData`, which only the
/// game's own data may fire.
std::vector<std::string_view> Sc2OfferedEvents(wem::ProfileId profile);

/// The i18n key of what @p event does in the game; null for one the game has
/// no handler for.
const char* Sc2EventTipKey(std::string_view event);

/// What @p event's option string holds, spelled as the game's own files spell
/// it, to type over (`Out 0 000000`); empty for an event that reads none.
std::string_view Sc2EventOptionExample(std::string_view event);

/// What an event's option names, for the form to offer it: one of the game's
/// sounds, lights or splats, a model of its storage, one of the model's own
/// cameras or videos, or a fade or fog spelled out field by field. `Free` is
/// typed as it stands.
enum class Sc2OptionKind : u8 { Free, Sound, Light, Splat, Model, Camera, Video, Fade, Fog };
Sc2OptionKind Sc2OptionKindOf(std::string_view event);

/// Whether @p event does nothing with no option. `Evt_Fade` does worse: the
/// game reads none as a cut to black.
bool Sc2OptionNeeded(std::string_view event);

// `Evt_Fade`'s and `Evt_Light`'s options, which the viewer plays as well.
using io::FormatSc2Fade;
using io::FormatSc2Light;
using io::kSc2FadeCurves;
using io::ParseSc2Fade;
using io::ParseSc2Light;
using io::Sc2Fade;
using io::Sc2LightPick;

/// `Evt_Fog`'s: `In <density %> <RRGGBB> <falloff %> <starting height>`, or
/// `Out`, which ends the fog it began.
struct Sc2Fog {
    bool in = true;
    f32 density = 30.0f;
    u32 rgb = 0x808080u;
    f32 falloff = 70.0f;
    f32 height = 0.0f;
};
Sc2Fog ParseSc2Fog(std::string_view option);
std::string FormatSc2Fog(const Sc2Fog& fog);

/// `Evt_RTT`'s: one of the model's cameras, then the render target channel it
/// draws into, 1 to 7.
struct Sc2RttPick {
    std::string camera;
    u32 channel = 1;
};
inline constexpr u32 kSc2RttChannels = 7;
Sc2RttPick ParseSc2Rtt(std::string_view option);
std::string FormatSc2Rtt(const Sc2RttPick& rtt);

/// A storage listing's path as the game names the asset, from its `assets/`
/// folder on: `Evt_Spawn` reads no mod's folder. A path with none stays.
std::string Sc2AssetPath(std::string_view listed);

/// @p tree's cameras by name, as `Evt_RTT` names one.
std::vector<std::string> Sc2ModelCameras(const wem::NodeTree& tree);
/// The videos @p document's textures play, as a movie event names one: the
/// file's name with no folder (`SM_PT05_TV.ogv`), spelled as the model does,
/// since the game matches it exactly.
std::vector<std::string> Sc2ModelVideos(const wem::Document& document);

/// @p event where no node of @p tree is named so, else `<event> 01`, `02`, ...,
/// as the Art Tools number a copy.
std::string Sc2EventNodeName(const wem::NodeTree& tree, std::string_view event);

/// @p node's properties with its StarCraft II event and option set. A name
/// that began with the old event (`Evt_Sound 01`) follows to the new one, the
/// rest of it kept; a name of the user's own is left alone.
NodeProps WithSc2Event(const wem::NodeTree& tree, u32 node, std::string event, std::string option);

/// What @p node fires, for a list row beside its name: `Evt_Sound  Terran_ExplosionLarge`.
/// Empty for a node that fires no StarCraft II event.
std::string Sc2EventBrief(const wem::Node& node);

} // namespace whiteout::flakes::edit

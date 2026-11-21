#pragma once

// A host's `CORN` nodes crossed (P1.18, D§14; CORN_FIT_REDESIGN.md §4.8) as
// steps over a `HostPlan`: each node's effect fitted, the host's clips
// settled, then each node's records assembled by stages over a `NodeCrossing`.

#include "fit_common.h"

#include "renderer/corn_effects/corn_guide.h"

#include <map>
#include <set>
#include <string_view>
#include <tuple>

namespace whiteout::flakes::corn_fit {

/// One `CORN` node: its effect fitted, before the clips are settled.
struct NodePlan {
    u32 node = 0;
    CornNodeFate fate;
    /// Held by one of the host's memos; null: `fate.stop` says why.
    const EffectFit* fit = nullptr;
    renderer::corn_effects::CornGuide guide;
    /// `Multiplier`'s steps over the value fitted at; empty: none.
    std::vector<std::vector<std::pair<f32, f32>>> rate;
    /// A burst, or a spawner born late or dying.
    bool once = false;
    /// The node's spawn event mark (`kWc3Fired`) and the spawn's clip its
    /// guide matches; 0: the model's own effect, played by its clips.
    i64 fired = 0;
    std::string firedClip;
};

/// What the host's steps share.
struct HostPlan {
    HostPlan(wem::Document& staged, const ReadFn& read, wem::Diagnostics& diagnostics,
             const TextureName& texture, std::vector<CornNodeFate>* fates, const TrailSpeed& trail,
             const SpriteProfile& sprite, const WeatherPatch& weather);

    wem::Document& staged;
    const ReadFn& read;
    wem::Diagnostics& diagnostics;
    const TextureName& texture;
    std::vector<CornNodeFate>* fates;
    const TrailSpeed& trail;
    /// What every node's fit starts from: the host's clips, the game's attributes.
    FitOptions base;
    std::vector<NodePlan> plans;
    // One read per effect, and one fit per effect and node values: a model
    // hangs one effect on many nodes (the pit lord's six back fires).
    std::map<std::string, std::optional<corn_read::ReadResult>> effects;
    std::map<std::tuple<std::string, std::vector<AttributeWrite>, bool>, EffectFit> fitted;
    // Fits again in a node's own frame, for an effect whose quads' axes read
    // at rest (F2), and at its node's own speed, for one whose trails are
    // laid by distance (F7).
    std::map<std::tuple<std::string, std::vector<AttributeWrite>, bool,
                        std::array<std::array<f64, 3>, 3>, f64, bool>,
             EffectFit>
        framedFits;
    /// The clip the host plays first, the clip what an effect does once plays
    /// in, and the Death added for the game's removal of the model;
    /// `wem::kInvalidIndex`: none.
    u32 first = wem::kInvalidIndex;
    u32 starter = wem::kInvalidIndex;
    u32 removal = wem::kInvalidIndex;
    /// Where the life flipbooks kept are said, for the export to write; null:
    /// none is kept.
    CornFlipbooks* flipbooks = nullptr;
    std::vector<cross::Sc2CornCrossing> out;
};

// The host's steps, in the order `CrossCorn` runs them.

/// Each node's effect read and fitted (host_nodes.cpp).
void PlanNodes(HostPlan& host);
/// Where what an effect does once plays: the first clip, once, or a Birth
/// added as its first lap (host_clips.cpp).
void SettleFirstLap(HostPlan& host);
/// A Death for the game's removal of the model, where an effect stops only
/// then (host_clips.cpp).
void AddDeath(HostPlan& host);
/// The life flipbooks the model's budget keeps, each named for the texture
/// it writes; the rest drawn by their keys alone (host_flipbooks.cpp).
void KeepFlipbooks(HostPlan& host);
/// Each node's crossing assembled (host_cross.cpp).
void CrossNodes(HostPlan& host);

/// One node's crossing as it is assembled: what its stages share.
struct NodeCrossing {
    HostPlan& host;
    NodePlan& plan;
    const wem::Node& node;
    /// Each clip of the host, as the effect plays in it.
    std::vector<ClipPlay> plays;
    /// The looping clips what the effect does once plays on every lap of.
    std::string laps;
    cross::Sc2CornCrossing crossing;
    /// The clips the guide has the effect off in: a baked layer's sprites
    /// hide there.
    std::vector<u32> hidden;
    /// The clips whose multiplier holds 0 throughout (F6), and `plays` with
    /// the effect off in them.
    std::vector<u32> starved;
    std::vector<ClipPlay> starvedPlays;
    /// The layers born by the multiplier, where a clip starves it.
    std::set<std::string> multiplied;
    /// Each layer's first sprite and its first record in `crossing`.
    std::map<std::string, std::size_t> spritesOf;
    std::map<std::string, std::size_t> firstOf;
    /// A record and the trail it lays, linked once every layer has its
    /// records (D§7.4).
    std::vector<std::pair<std::size_t, LayerFit::Trail>> links;
    u32 records = 0;

    /// A warning under the node's name.
    void Warn(const std::string& what) const;
    /// The node does not cross: @p why is its warning and its fate.
    void Stop(const std::string& why);
};

// A node's stages, in order (host_cross.cpp). False: the node stops there,
// its fate said.
bool PlayClips(NodeCrossing& x);
bool MarkStops(NodeCrossing& x);
bool MarkStarts(NodeCrossing& x);
bool ReportLedger(NodeCrossing& x);
bool HideWhereOff(NodeCrossing& x);
bool TakeHeads(NodeCrossing& x);
bool TakeLayers(NodeCrossing& x);
bool TakeStrips(NodeCrossing& x);
bool TakeRiders(NodeCrossing& x);

/// The effect a `CORN` node names: its source (`.pkfx`) or its build (`.pkb`);
/// the game ships the build. Either is tried, as the viewer does.
std::optional<std::vector<u8>> ReadCornEffect(const std::string& path, const ReadFn& read);

/// Whether a clip's name starts with @p kind (lower case), case ignored: how
/// the host census sorts clips (D§14.2).
bool ClipIs(const std::string& name, std::string_view kind);

/// The name the game knew @p clip by, before the export renumbered it.
const std::string& Wc3Name(const wem::Clip& clip);

/// Where the spawn marked @p fired plays in @p clip; none where it does not.
std::vector<Fire> FiresIn(const wem::Clip& clip, i64 fired);

/// Whether @p plan's effect plays in clip @p c of the host: as its guide has
/// the clip, or a spawn's as its guide has the spawn's clip, where it fires.
bool EffectOn(const HostPlan& host, const NodePlan& plan, u32 c);

/// How long what @p fit births once the effect stops shows past the stop
/// (D§7.3); negative when it births nothing then.
f64 StopLength(const EffectFit& fit);

/// How long @p fit's records fade once the effect stops (D§14.4); negative
/// when none fades.
f64 FadeLength(const EffectFit& fit);

} // namespace whiteout::flakes::corn_fit

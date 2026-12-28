#pragma once

// ============================================================================
// The parts of `--draw-trace` that set a scenario up or print about it: the
// Diablo III outfit, `.m3a` attaches, sequence resolution, the solver and
// ragdoll arms, the selection overlay and the listings/probes. Split from
// draw_trace.cpp, which keeps the capture itself.
// ============================================================================

#include "cli/cli_options.h"
#include "whiteout/flakes/types.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {
struct SequenceInfo;
}
namespace whiteout::flakes::io {
struct D4PlayerDesc;
}
namespace whiteout::flakes::renderer {
class RenderService;
class SceneManager;
namespace model {
struct Actor;
}
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes::harness::draw_trace {

using Actors = std::span<renderer::model::Actor* const>;

/// `spec` is an index if it parses as one, else a case-insensitive substring of
/// a sequence name, `+` standing in for a space. -1 when nothing matches, which
/// callers treat as "leave it alone": a corpus curated against one build should
/// not hard-fail on a model whose export lacks the sequence.
i32 ResolveSequenceSpec(const std::vector<SequenceInfo>& seqs, const std::string& spec);

/// Dress a Diablo III character by item name, before the settle so the capture
/// never sees it undressed. A no-op without `--d3-equip` or D3 compiled out.
void ApplyD3Outfit(renderer::RenderService& renderer, renderer::SceneManager& scene, Actors spawned,
                   const cli::AnimScenario& anim, const std::filesystem::path& model,
                   const std::string& contentRoot);

/// Give a Diablo II Resurrected player its `--d2r-item`s and a unit its
/// `--d2r-weapon-class`, BEFORE the spawn: the items are part of what the unit
/// is put together from, the class picks the clip list. Keyed by @p model,
/// so it takes a unit file's path. A no-op without them or D2R compiled out.
void DressD2rUnit(renderer::RenderService& renderer, const cli::AnimScenario& anim,
                  const std::filesystem::path& model);

/// Choose its `--d2r-part`s after the spawn, through the restyle the Parts
/// popup takes, before the settle.
void ApplyD2rParts(renderer::RenderService& renderer, Actors spawned, const cli::AnimScenario& anim,
                   const std::filesystem::path& model);

/// Have an Overwatch model open with its `--ow-look`; before the spawn.
void SetOwLook(renderer::RenderService& renderer, const cli::AnimScenario& anim);
/// Hide an Overwatch model's `--ow-hide` parts, as its Parts popup does.
void SetOwParts(renderer::RenderService& renderer, Actors spawned, const cli::AnimScenario& anim);

/// What a Diablo IV player, mount or NPC spawns in: its `--outfit`
/// (D4PlayerDesc::Parse's words). Null without one.
std::shared_ptr<const io::D4PlayerDesc> D4OutfitFor(renderer::RenderService& renderer, const cli::AnimScenario& anim,
                                                    const std::filesystem::path& model);

/// Dye every spawned Diablo IV actor with `--d4-dye`, before the settle.
void ApplyD4Dye(renderer::RenderService& renderer, Actors spawned, const cli::AnimScenario& anim);

/// Turn a world map object's doodad sets on, before the settle. A no-op
/// without `--wmo-doodad-sets` or `.m2` support compiled out.
void ApplyWmoDoodadSets(renderer::RenderService& renderer, Actors spawned,
                        const cli::AnimScenario& anim);

/// Merge each `.m3a` into every spawned `.m3`, before the scenario resolves a
/// sequence name; a path not on disk is read through the scene's storages.
/// Nullopt on success, else the exit code.
std::optional<i32> AttachAnimations(renderer::SceneManager& scene, Actors spawned,
                                    std::span<const std::filesystem::path> files);

/// `--draw-trace-anim-list`, `-particle-list`, `-ribbon-list`: print and report
/// true, after which the run ends. False when none was asked for.
bool PrintListing(renderer::RenderService& renderer, renderer::model::Actor& hero,
                  const std::vector<SequenceInfo>& seqs, const cli::AnimScenario& anim);

/// Start sequence, global loops, pose solvers and the ragdoll: everything a
/// scenario sets before frame 0.
void ApplyScenario(renderer::RenderService& renderer, Actors spawned,
                   const std::vector<SequenceInfo>& seqs, const cli::AnimScenario& anim);

/// Select every `stride`th vertex and face of every geoset, and hover the next.
void SelectMeshElements(renderer::RenderService& renderer, Actors spawned, i32 stride);

/// The modelling levels' overlay (EDIT_MODE_MODELLING_PLAN.md MR1): `display`
/// as `--draw-trace-display` spells it, face pairs, every `edgeStride`th edge
/// selected by its own state, and a hover of `hoverKind`. False, with the
/// reason on stderr, when a spec does not parse or a hover moved a revision.
bool ApplyModellingOverlay(renderer::RenderService& renderer, Actors spawned,
                           const std::string& display, bool facePairs, i32 edgeStride,
                           const std::string& hoverKind);

/// The UV workspace's edge marks (EDIT_MODE_UV_PLAN.md U9): every `stride`th
/// edge of every geoset a mark, drawn dashed, and the edge after it a cut.
void MarkUvEdges(renderer::RenderService& renderer, Actors spawned, i32 stride);

/// Mark the listed geoset ids (`"3"`, `"0,4"`) Selected on every actor: the
/// geoset marks the Mesh workspace draws (EDIT_MODE_MESH_DESIGN.md §4.1).
/// False when the list does not parse.
bool MarkGeosets(renderer::RenderService& renderer, Actors spawned, const std::string& ids);

/// Hide every geoset but the listed ids from the view, as the viewer's Geosets
/// menu does: a footprint to hold a mark's pixels to.
bool ShowOnlyGeosets(renderer::RenderService& renderer, Actors spawned, const std::string& ids);

/// Put a weight view up on every actor: `spec` is `<view>[:<node>]`, where the
/// view is `bone`, `influences`, `count`, `problems` or `stretch`
/// (EDIT_MODE_SKIN_DESIGN.md §4.2). False when it does not parse.
bool SetWeightView(renderer::RenderService& renderer, Actors spawned, const std::string& spec);

/// `--draw-trace-anim-probe` before the capture: the skinning plumbing.
void PrintProbeSetup(renderer::model::Actor& hero);
/// ... and during it: a pose hash, the clips and the model's lights.
void PrintProbeFrame(renderer::model::Actor& hero, i32 frame);
/// `--draw-trace-attach-list` after frame 0.
void PrintAttachments(renderer::model::Actor& hero);

} // namespace whiteout::flakes::harness::draw_trace

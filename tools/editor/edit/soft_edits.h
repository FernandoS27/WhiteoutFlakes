#pragma once

// ============================================================================
// The Workshop's Soft Body edits (EDIT_MODE_SOFTBODY_DESIGN.md §5, §6): a
// region of the model made a soft body, remade, removed, its small weights
// folded, its softness painted. Each one journal entry.
//
// No kind of their own: each is a `PhysicsEdit` (physics_edits.h). Make, Remake,
// Remove and the fold keep the meshes, whose layers and skin they write; a
// softness stroke keeps the body's four layers alone.
//
// Device-free and UI-free, as physics_edits.h is. The kinds are named here and
// not included: a file that makes or commits one includes that kind's header.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>
#include <whiteout/models/wem/physics/soft.h>
#include <whiteout/models/wem/physics/soft_lumps.h>
#include <whiteout/models/wem/physics/soft_region.h>
#include <whiteout/models/wem/physics/soft_step.h>
#include <whiteout/models/wem/profile.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct AnimEdit;       // anim_edits.h
struct PhysicsEdit;    // physics_edits.h
struct PhysicsState;   //
struct SceneImageEdit; // scene_edits.h
struct StageEdit;      // pose_stage_edits.h

/// What a body made with no name is called, and the made bones of a file
/// after it: a name in the model, as a bone's is, not a word of the interface.
inline constexpr const char* kSoftDefaultName = "Soft";

/// Whether Make copies every bone unless told not to: a game whose clips play
/// their physics from its source (StarCraft II, Heroes) puts back the keys of
/// a bone a body uses as it is, so its motion would be lost there.
bool SoftCopiesEveryBone(wem::ProfileId profile);

/// What Make is asked for (§4.2's Region and Lumps).
struct SoftMakeOptions {
    std::string name; ///< Empty: `kSoftDefaultName`, then numbered.
    f32 blend = 0.15f;
    u32 detail = 0;
    bool copyAll = false;
    bool chainsAsTheyAre = false;
    std::vector<wem::SoftPart> inside; ///< What the body keeps clear of.
    /// Keep clear of every part found in or against the region's solid (§5.4),
    /// as the panel's Make does; @ref inside is then not read.
    bool insideFound = false;
    /// Parts that ride the body rigidly (§5.4): a mesh, or a material's faces
    /// of one. A part the region does not hold joins it.
    std::vector<wem::SoftPart> riders;
};

/// The weights a point the lanes are solved for, by the profile the model is
/// edited as: a classic group's eight equal shares, else the profile's count.
struct SoftTarget {
    u32 cap = 4;
    bool equalShares = false;
};
SoftTarget SoftTargetOf(wem::ProfileId profile);

/// Why @p region cannot be a soft body, as a catalog key; null when it can
/// (§5.1): no point with a face, a cloth's faces, a billboard, or points
/// another soft body holds.
const char* CanMakeSoft(const wem::Document& document, u32 model, std::span<const wem::SoftMeshPoints> region);

/// *Detail* as the tool proposes it for a region counted (§6.2): 16 where a few
/// bones carry most of it and there are points enough to place them among, 0
/// where many bones carry a small share each.
u32 ProposedSoftDetail(const wem::SoftCount& count);

/// What the panel reads of a soft body, or of points before they are one
/// (§4.2, §5.3, §6.2).
struct SoftReadout {
    wem::SoftCount count; ///< Under the weights a point the profile holds.
    u32 modelPoints = 0;  ///< Every vertex a face of the model draws.
    /// The lumps by kind: a body's own, or what Make would make.
    u32 asTheyAre = 0;
    u32 copies = 0;
    u32 surface = 0;
    u32 claimed = 0; ///< Lumps an effect's place claimed, of the surface ones.
    u32 riders = 0;  ///< Lumps of the parts that ride rigidly: one a part a bone (§5.4).
    u32 riderPoints = 0;
    /// Why bones are copied: something outside the region rides them or a bone
    /// below them; else a bone that carries skin hangs below; else a pose stage
    /// places or reads them (`wem::SoftBoneIsStaged`).
    u32 ridden = 0;
    u32 below = 0;
    u32 staged = 0;
    /// Points of an edge blend that can only be all soft or all stiff (§5.3).
    u32 allOrNone = 0;
    /// The bones the surface lumps are on, and the share of the region they carry.
    u32 surfaceBones = 0;
    f32 reach = 0.0f;
    u32 cap = 4;
    /// A body's lanes were solved for this profile's weights a point.
    bool lanesForProfile = true;
    f32 size = 0.0f; ///< The largest side of the region's box.

    /// The bones an exported file gains (§6.2).
    u32 added() const {
        return copies + surface + riders;
    }
};

/// Body @p body of @p model as @p profile holds it.
SoftReadout ReadSoftBody(const wem::Document& document, u32 model, wem::ProfileId profile, u32 body);
/// @p region counted, with the lumps @p options would make of it: nothing is written.
SoftReadout ReadSoftRegion(const wem::Document& document, u32 model, wem::ProfileId profile,
                           std::span<const wem::SoftMeshPoints> region, const SoftMakeOptions& options);

/// The points a way of choosing gives (§5.1), a part a mesh.
std::vector<wem::SoftMeshPoints> SoftRegionOfMeshes(const wem::Model& model, std::span<const u32> meshes);
std::vector<wem::SoftMeshPoints> SoftRegionOfMaterials(const wem::Model& model, std::span<const u32> slots);
/// The points that take at least half their weight from @p bones.
std::vector<wem::SoftMeshPoints> SoftRegionOfBones(const wem::Model& model, std::span<const u32> bones);
/// The points body @p body holds.
std::vector<wem::SoftMeshPoints> SoftRegionOfBody(const wem::Model& model, u32 body);

/// One of a soft body's own parts: a mesh's faces of one material.
struct SoftOwnPart {
    wem::SoftPart part;
    u32 points = 0;     ///< Its vertices that are the body's.
    bool rides = false; ///< It is one of the body's riders, by itself or by its whole mesh.
};

/// The parts body @p body holds a point of, by mesh, then by material: what
/// *Rides rigidly* is offered for (§5.4). A Drip's strands are not one.
std::vector<SoftOwnPart> SoftPartsOfBody(const wem::Model& model, u32 body);

/// *Make*: @p region a soft body, its softness from *Blend*, a lump for every
/// bone it rides and @p options' detail on the surface, its lanes solved for
/// @p profile. @p made receives its id. A part of @p options' riders that the
/// region does not hold joins the body to ride it.
PhysicsEdit MakeSoft(wem::Document& document, u32 model, wem::ProfileId profile,
                     std::span<const wem::SoftMeshPoints> region, const SoftMakeOptions& options, u32* made,
                     wem::SoftMakeReport* report = nullptr);

/// *Remake*: the body with @p settings' id takes its name, blend, detail,
/// copies, chains, what it keeps clear of and what rides it, and its lumps and
/// lanes are made again. A point whose softness was painted keeps it. Empty
/// when that leaves the body as it was. Where the lumps are numbered again, a
/// clip baked with the body goes back to its source: @p unbaked is how many.
///
/// *Rides rigidly* (§5.4): a part newly in @p settings' riders joins the body
/// with its points that no body holds; one no longer there is let go, and the
/// points that joined to ride leave. A part that was the body's own before it
/// rode is soft again.
PhysicsEdit RemakeSoft(wem::Document& document, u32 model, wem::ProfileId profile, const wem::SoftBody& settings,
                       wem::SoftMakeReport* report = nullptr, u32* unbaked = nullptr);

/// How a body's lumps follow its effects over a clip (§6.6), as the mean miss
/// over the largest move: with its *Detail* as it is, and as a remake at
/// another would leave it. And the worst point's miss as it is: one point's,
/// which says that the lumps fail somewhere and not that more of them would not.
struct SoftDetailTrial {
    f32 now = 0.0f;
    f32 worst = 0.0f;
    f32 remade = 0.0f;
};

/// Body @p body in @p clip, measured at a few times across it, and measured
/// again on a copy remade at @p detail. A remake numbers the lumps again and
/// costs every bake, so it is tried before it is offered. Nothing is written.
SoftDetailTrial TrySoftDetail(const wem::Document& document, u32 model, wem::ProfileId profile, u32 body, u32 clip,
                              u32 detail);

/// A mesh as the tool's *Meshes* list shows it (§5.1).
struct SoftMeshRow {
    u32 mesh = wem::kInvalidIndex;
    u32 points = 0; ///< The vertices its faces draw.
    u32 free = 0;   ///< Those no soft body holds.
    u32 held = 0;   ///< Those the body holds as its own.
    u32 rides = 0;  ///< Those that joined the body to ride it rigidly.
    u32 other = 0;  ///< Another soft body that holds a point of it: its id, or 0.
    /// Why none of its free points can go soft, as a catalog key; null when
    /// they can, or it has none.
    const char* refusal = nullptr;
};

/// The meshes of @p model a soft body may hold, in mesh order, as body @p body
/// has them; 0 is no body yet. A Drip's strands are no row: they are its body's
/// own making.
std::vector<SoftMeshRow> SoftMeshRows(const wem::Document& document, u32 model, u32 body);

/// Why body @p body's region cannot change so, as a catalog key; null when it
/// can: a point of @p add is another body's or cannot be soft (`CanMakeSoft`),
/// or the change would leave the body no point of its own.
const char* CanChangeSoftRegion(const wem::Document& document, u32 model, u32 body,
                                std::span<const wem::SoftMeshPoints> add,
                                std::span<const wem::SoftMeshPoints> remove);

/// *Meshes* on a made body (§5.1): @p add's points join it and @p remove's
/// leave it, and its lumps and lanes are made again. Its name, its settings,
/// its effects and where they act stay. A point that joins takes the blend's
/// softness, one that rode rigidly is soft as the rest, and one that leaves is
/// its own skin's again. A part that rode and is named whole no longer rides;
/// what became the body's own is no longer kept clear of; a Bulge or a Ripple
/// whose place left with a mesh starts again at `SoftDefaultPlace`. A Drip's
/// strands stay as they were built: `RemakeSoftDrip` hangs them again. Empty
/// when nothing changes or `CanChangeSoftRegion` refuses. @p unbaked as
/// `RemakeSoft`'s.
PhysicsEdit ChangeSoftRegion(wem::Document& document, u32 model, wem::ProfileId profile, u32 body,
                             std::span<const wem::SoftMeshPoints> add, std::span<const wem::SoftMeshPoints> remove,
                             wem::SoftMakeReport* report = nullptr, u32* unbaked = nullptr);

/// *Remove*: the body, its layers and its channels gone. What a fold changed
/// in the skin stays. A Drip's strands are bones and a mesh, which this entry
/// does not hold: `RemoveSoftDrip` takes them first, and with strands standing
/// this is empty.
PhysicsEdit RemoveSoft(wem::Document& document, u32 model, u32 body);

/// The record with @p value's id replaced by @p value, its lumps left as they
/// are: a name, an effect's setting.
PhysicsEdit SetSoft(wem::Document& document, u32 model, const wem::SoftBody& value);

/// How many sections *Split the region into its own section* would split for
/// @p body: those of its meshes that draw a face with a point of it and a
/// face with none. A cloth's sections are no soft body's, and are left.
u32 SoftSplitSections(const wem::Document& document, u32 model, u32 body);

/// *Split the region into its own section* (§6.6): in each such section, the
/// faces with a point of the body move to a section of their own, with its
/// material, flags and channels. A geoset then names the region's bones and
/// lumps, and the one it left only its own bones. One entry; empty when there
/// is none to split. @p made is how many. Removing the body leaves them split.
PhysicsEdit SplitSoftRegion(wem::Document& document, u32 model, u32 body, u32* made = nullptr);

/// *Fold small weights* (§5.3): the body's points' weights under @p under
/// folded away, and its lanes solved again. It changes the model's skin, and
/// *Remove* does not undo it. @p plan receives what it did. Where the fold
/// numbers the body's lumps again, a clip baked with it goes back to its
/// source: @p unbaked is how many.
PhysicsEdit FoldSoftWeights(wem::Document& document, u32 model, wem::ProfileId profile, u32 body, f32 under,
                            wem::SoftFoldPlan* plan = nullptr, u32* unbaked = nullptr);

// ---- Effects and when they act (§8, §9) ---------------------------------------

/// A kind's catalog key, and what an effect of it is called until it is named.
const char* SoftEffectKey(wem::SoftEffectKind kind);
const char* SoftEffectName(wem::SoftEffectKind kind);

/// An effect of @p kind added to body @p body at its kind's defaults, named
/// @p name, or for its kind when that is empty, and numbered past the first of
/// a name. An Inflate or a Bulge starts along the surface on a body with lumps
/// spread over it, and along the bones on one whose lumps are its bones
/// (§8.1). One that acts from a place starts at `SoftDefaultPlace`; where that
/// place claims lumps the body's clips go back to their source, and
/// @p unbaked receives how many. @p made receives its id. Empty for a Drip,
/// which adds bones and a mesh: `AddSoftDrip`.
PhysicsEdit AddSoftEffect(wem::Document& document, u32 model, u32 body, wem::SoftEffectKind kind, u32* made,
                          const std::string& name = {}, u32* unbaked = nullptr);

/// The effect with @p value's id replaced by @p value: its settings, its
/// Amount, its place, its name. Its id and its kind are its own.
///
/// A Bulge's place, or an Inflate's toward one, claims seven lumps of its own
/// where they pay (§6.2). When what it claims changes they are made again and
/// the body's lanes bound again, every other lump keeping its number, and a
/// clip baked with the body goes back to its source: @p unbaked is how many,
/// for the caller to say, since the whole of a clip's bake goes with it.
PhysicsEdit SetSoftEffect(wem::Document& document, u32 model, u32 body, const wem::SoftEffect& value,
                          u32* unbaked = nullptr);

/// The effect gone, with its spans in every clip and the lumps its place
/// claimed. Empty for a Drip whose strands stand: `RemoveSoftDrip`. @p unbaked
/// as `SetSoftEffect`'s.
PhysicsEdit RemoveSoftEffect(wem::Document& document, u32 model, u32 body, u32 effect, u32* unbaked = nullptr);

// ---- Drip (§8.6): the one effect that adds bones and a mesh ------------------

/// The body's Drip, or null: a body has one, its strands being one mesh.
const wem::SoftEffect* SoftDripOf(const wem::SoftBody& body);

/// Whether @p node is a bone of one of @p body's strands. It is its Drip's to
/// pose: it has no *Swings*.
bool SoftIsStrandBone(const wem::SoftBody& body, u32 node);

/// Whether the strands built for @p before are not the ones @p after asks for:
/// where they hang, how many, how thick, or of what material.
bool SoftDripNeedsStrands(const wem::SoftEffect& before, const wem::SoftEffect& after);

/// What a Drip's edit did.
struct SoftDripReport {
    u32 strands = 0;
    u32 bones = 0;
    u32 unbaked = 0; ///< Clips baked with the body, put back to their source.
};

/// A Drip added to body @p body with its strands (§8.6): three bones a site
/// and one mesh for them all, which are the body's own points, and its lumps
/// made again for them. Its settings are @p from's, or its kind's defaults.
/// One entry. Empty when the body has a Drip. @p made receives its id.
SceneImageEdit AddSoftDrip(wem::Document& document, u32 model, wem::ProfileId profile, u32 body, u32* made,
                           SoftDripReport* report = nullptr, const wem::SoftEffect* from = nullptr);

/// *Remake strands*: the body's Drip's strands taken out and built again for
/// its settings and the body as they stand. One entry.
SceneImageEdit RemakeSoftDrip(wem::Document& document, u32 model, wem::ProfileId profile, u32 body,
                              SoftDripReport* report = nullptr);

/// The Drip gone with its strands, their bones and their mesh, and its spans
/// in every clip. One entry. @p unbaked receives how many clips baked with the
/// body went back to their source: those that keyed its strands' bones.
SceneImageEdit RemoveSoftDrip(wem::Document& document, u32 model, wem::ProfileId profile, u32 body, u32 effect,
                              u32* unbaked = nullptr);

/// One of a Drip's sites: where a strand hangs from.
struct SoftSite {
    wem::SoftPlace place; ///< A mesh, a face and weights on it. It has no radius.
    f32 thickness = 0.0f; ///< Its strand's, of the region's size; 0 is the Drip's.
};

/// The sites of @p body's Drip: the ones placed by hand; or, while it finds
/// its own, where its strands were built, each as a place on the body's own
/// surface with the thickness it was built at, so that taking them in hand
/// moves none. Empty when the body has no Drip.
std::vector<SoftSite> SoftSitesOf(const wem::Document& document, u32 model, u32 body);

/// The body's Drip's sites placed by hand at @p sites, and its strands built
/// again for them (§8.6). No site puts it back to finding its own. One entry.
/// Empty when the body has no Drip.
SceneImageEdit SetSoftSites(wem::Document& document, u32 model, wem::ProfileId profile, u32 body,
                            std::span<const SoftSite> sites, SoftDripReport* report = nullptr);

/// What *Make the lumps real bones* did.
struct SoftBonesReport {
    u32 bodies = 0;  ///< Soft bodies that went.
    u32 bones = 0;   ///< Bones made: one a copy and one a surface lump.
    u32 keys = 0;    ///< Keys they took from the lumps' baked tracks.
    u32 unbaked = 0; ///< Clips an effect acted in that were not baked: lost.
};

/// *Make the lumps real bones* (D1, §6.2): every soft body of the document, its
/// copies and surface lumps bones, its lanes skin weights for @p profile, its
/// baked tracks node keys. One way: the bodies, their effects and their spans
/// go. One entry. Empty when @p model has no soft body.
SceneImageEdit SoftToBones(wem::Document& document, u32 model, wem::ProfileId profile,
                           SoftBonesReport* report = nullptr);

/// §8.10: one click that sets a body's effects and where they act.
enum class SoftQuickStart : u8 {
    JellyBelly,
    Slime,
    Balloon,
    CartoonBounce,
    MeltAway,
    Heartbeat,
    WaterElemental,
    SlimeOnSkeleton,
    Count,
};

/// Its catalog key, and the name a command says it by.
const char* SoftQuickStartKey(SoftQuickStart start);
const char* SoftQuickStartName(SoftQuickStart start);

struct SoftQuickReport {
    u32 effects = 0; ///< Effects added, or a Jiggle set.
    u32 clips = 0;   ///< Clips a span was placed in.
    u32 unbaked = 0; ///< Clips baked with the body, put back to their source.
};

/// @p start on @p body (§8.10): its effects added to what the body has, and
/// their spans placed in the clips the start names by what they are called
/// (Stand, Walk, Attack, Death, Birth, Spell). A body has one Jiggle: where it
/// has one already, that one takes the start's preset, and one Drip. One
/// entry. Empty when nothing was added.
SceneImageEdit SoftQuickStartEdit(wem::Document& document, u32 model, wem::ProfileId profile, u32 body,
                                  SoftQuickStart start, SoftQuickReport* report = nullptr);

// ---- Bones with no parent (§6.2): the link offer ---------------------------

/// A bone a soft body rides that hangs from nothing, and what the offer would
/// link it to.
struct SoftLinkPlan {
    u32 bone = wem::kInvalidNode;
    /// The bone it shares the most skin with, of those that reach the trunk;
    /// none when it shares skin with no such bone.
    u32 to = wem::kInvalidNode;
    f32 shared = 0.0f; ///< That skin, as a share of the body's points.
};

/// The link offer for body @p body (§6.2): each bone it rides that has no
/// parent, in node order. The trunk is not one of them: of the trees the body
/// rides, the one that carries the most of it. Nor is a bone a Link stage
/// drives already. Links are planned from the trunk outward, so no two bones
/// are linked to each other.
std::vector<SoftLinkPlan> PlanSoftLinks(const wem::Document& document, u32 model, u32 body);

/// The offer taken: a Link stage for each planned bone that has a bone to be
/// linked to, named @p name and numbered. Its source is off, as every Link's
/// starts: the model plays as it did until an animation turns it on. One
/// entry. @p made receives how many.
StageEdit LinkSoftParentless(wem::Document& document, u32 model, u32 body, const char* name = "Link",
                             u32* made = nullptr);

/// The body's Jiggle, or null: a body has one (§8.3).
const wem::SoftEffect* SoftJiggleOf(const wem::SoftBody& body);

/// *Swings* (§8.3) for the bones in @p nodes that @p body uses as they are.
/// Empty when none of them is one, or nothing changes.
PhysicsEdit SetSoftSwings(wem::Document& document, u32 model, u32 body, std::span<const u32> nodes, bool on);
/// *Swings* back at its default: by the rig's roles, the trunk, the limbs,
/// the hands and the fingers off, the rest on. Empty when it stands there.
PhysicsEdit ResetSoftSwings(wem::Document& document, u32 model, u32 body);
/// How many bones @p body uses as they are, and how many of them swing.
void SoftSwingCount(const wem::SoftBody& body, u32& bones, u32& swinging);

/// How far @p jiggle's swing moves the body in a clip, as a share of the
/// body's size. @p over is that clip's run's (`SoftJiggleResult::over`): the
/// most one way of swinging moves a point, over the *Limit*, which the ceiling
/// then holds to 1.
f32 SoftSwingReach(const wem::SoftEffect& jiggle, f32 over);
/// Under this share of the body's size a swing is not seen.
constexpr f32 kSoftSwingSeen = 0.01f;

// ---- Kicks (§8.3) and what the body meets --------------------------------

/// One of a Jiggle's kicks: an instant change of speed round a place.
struct SoftKick {
    u32 id = 0;           ///< In its body's effect ids: its marks are that id's spans.
    wem::SoftPlace place; ///< A mesh, a face and weights on it. It has no radius.
    /// Model space; none is into the body at its place.
    Vector3f direction{0, 0, 0};
    /// In g. A body swings as a whole by the share of it a kick reaches, so
    /// one of a few g is not seen: this one is.
    f32 strength = 10.0f;
};

/// How long the span a mark is kept as is, seconds: its start is the mark.
constexpr f32 kSoftKickMarkSeconds = 0.05f;

/// The kicks of @p body's Jiggle, in order.
std::vector<SoftKick> SoftKicksOf(const wem::SoftBody& body);
/// Whether @p id is one of them.
bool SoftIsKick(const wem::SoftBody& body, u32 id);

/// A kick added to the body's Jiggle: @p kick's place, direction and
/// strength, under the body's next effect id, which @p made receives. Given
/// no place it lands on the body's front (a Bulge's `SoftDefaultPlace`): one
/// with none does nothing. Empty when the body has no Jiggle.
PhysicsEdit AddSoftKick(wem::Document& document, u32 model, u32 body, const SoftKick& kick, u32* made);
/// The kick with @p kick's id replaced by @p kick. Empty when nothing changes.
PhysicsEdit SetSoftKick(wem::Document& document, u32 model, u32 body, const SoftKick& kick);
/// The kick gone, with its marks in every clip.
PhysicsEdit RemoveSoftKick(wem::Document& document, u32 model, u32 body, u32 kick);

/// When kick @p kick lands in @p clip, seconds, ascending: its spans' starts.
std::vector<f32> SoftKickMarks(const wem::Document& document, u32 model, u32 clip, u32 body, u32 kick);
/// Its marks in @p clip replaced by @p seconds. One journal entry.
AnimEdit SetSoftKickMarks(wem::Document& document, u32 model, u32 clip, u32 body, u32 kick,
                          std::span<const f32> seconds);

/// What the body meets (§8.2, §8.3): the model's cloth colliders in
/// @p colliders, by id. Its Jiggle is kept out of them and a Bulge from
/// contact is pressed in by them. Empty when one is not the model's or nothing
/// changes. A body is made meeting every collider the model has.
PhysicsEdit SetSoftColliders(wem::Document& document, u32 model, u32 body, std::vector<u32> colliders);

/// The effect moved to stand @p before the one at that place in the list
/// (past the end: last). The shape effects run in the list's order (§7).
PhysicsEdit MoveSoftEffect(wem::Document& document, u32 model, u32 body, u32 effect, u32 before);

/// Whether any effect of any of @p model's soft bodies acts in @p clip: one
/// that is on, with a span there or on *In every animation* (§9).
bool SoftActsIn(const wem::Document& document, u32 model, u32 clip);

/// Where a clip's soft bodies stand with the bake (§11.4).
enum class SoftBakeState : u8 {
    None,      ///< Nothing soft acts in it, and nothing is baked.
    Unbaked,   ///< An effect acts in it and it is not baked: a file plays it without.
    Baked,     ///< Baked, and what went in still holds.
    OutOfDate, ///< Baked, and something that went in changed since.
};
SoftBakeState SoftBakeStateOf(const wem::Document& document, u32 model, u32 clip);

/// The clips of @p model whose soft bodies need the bake, in the order it
/// bakes them: `Unbaked` and `OutOfDate`.
std::vector<u32> SoftClipsToBake(const wem::Document& document, u32 model);

/// The bones a bake of @p clip keys in place for body @p body: its bones used
/// as they are, and those a chain of them holds below it (§6.5). Their hand
/// keys are kept in the bake's record, and an Unbake gives them back (§11.2).
/// Not a Drip's strands' bones, which are the body's own making: no hand keyed
/// them, and *Copy every bone* leaves them. Ascending.
std::vector<u32> SoftBonesKeyedInPlace(const wem::Document& document, u32 model, u32 body);

/// Whether @p effect reads a span as a progress, 0 at its start to 1 at its
/// end (§9), and not as a level: a Bulge that travels. Such an effect has no
/// *Everywhere*; it is placed.
bool SoftReadsProgress(const wem::SoftEffect& effect);

/// A setting held in the hand (a slider, a handle in the view): the document
/// shows the value being tried, outside the journal, and this keeps what was
/// there. Let go, it is one edit.
struct SoftEffectHold {
    u32 body = 0; ///< 0: nothing is held.
    wem::SoftEffect before;
    /// Moves with every write: what a preview steps again on.
    u64 serial = 0;

    bool held() const {
        return body != 0;
    }
};

/// @p value written over its effect of body @p body, outside the journal. The
/// first write of a hold keeps what was there. False when it is no effect of
/// the body's, or its settings are not its kind's.
bool TrySoftEffect(wem::Document& document, u32 model, u32 body, const wem::SoftEffect& value, SoftEffectHold& hold);

/// The hold let go: what was there put back, and the value tried returned as
/// the edit that sets it. Empty when nothing was held. @p unbaked as
/// `SetSoftEffect`'s.
PhysicsEdit FinishSoftEffect(wem::Document& document, u32 model, SoftEffectHold& hold, u32* unbaked = nullptr);

/// The hold let go, with what was there put back.
void CancelSoftEffect(wem::Document& document, u32 model, SoftEffectHold& hold);

/// The effect's spans in each of @p clips replaced by @p spans, one journal
/// entry. A clip's first span sets it up for the bake, as its first span in
/// Simulate does. No span clears it. A kick's id is an effect's here: its
/// spans' starts are its marks.
AnimEdit SetSoftSpansIn(wem::Document& document, u32 model, std::vector<u32> clips, u32 body, u32 effect,
                        std::span<const wem::SoftSpan> spans);

/// The clips of @p model an effect may be placed in: every one but a global loop.
std::vector<u32> SoftClips(const wem::Document& document, u32 model);

/// The animation to show @p body's effects in: @p preferred where one of them
/// is placed in it, else the first they are placed in, else @p preferred, a
/// Stand, the model's first. None (`wem::kInvalidIndex`) where it has none.
u32 SoftClipToShow(const wem::Document& document, u32 model, u32 body, u32 preferred);

/// Where an effect of @p kind starts on @p body, for one that acts from a
/// place: a Ripple at the body's lowest face, a Bulge on the forward-looking
/// face nearest the middle of its surface. No place for any other kind, or a
/// body with no face.
wem::SoftPlace SoftDefaultPlace(const wem::Document& document, u32 model, u32 body, wem::SoftEffectKind kind);

/// The place on @p body nearest @p point of the model at its bind: one of its
/// own whole faces (not a Drip's strands), and the weights on its first
/// triangle. No place for a body with no face. How a place is said by where it
/// is, by a caller that has no face's number.
wem::SoftPlace SoftPlaceNear(const wem::Document& document, u32 model, u32 body, const Vector3f& point);

/// The farthest a point @p plan changes would move in any clip of @p model,
/// sampled at 30 Hz: what the fold costs, said before it is taken (§5.3).
f32 SoftFoldLargestShift(const wem::Document& document, u32 model, const wem::SoftFoldPlan& plan);

/// How a softness brush writes (Skin's four).
enum class SoftBrushMode : u8 { Add, Subtract, Set, Smooth };

/// What a softness stroke journals: the set and the body's four layers of its
/// meshes. Taken before the first dab.
PhysicsState CaptureSoftStroke(const wem::Document& document, u32 model, u32 body);

/// A brush's live write: @p vertices of @p mesh, each by its own @p strengths
/// (0 to 1), toward @p value by @p mode. Only the body's points take it; each
/// is marked painted. Returns how many changed.
u32 PaintSoftness(wem::Model& model, u32 body, u32 mesh, std::span<const u32> vertices,
                  std::span<const f32> strengths, SoftBrushMode mode, f32 value);

/// The stroke's end: the lanes solved again for the new softness, and the
/// entry from @p before. A bone whose points were painted down is a copy from
/// here on, and one painted up again is used as it is: a clip baked with the
/// body then goes back to its source, and @p unbaked is how many did.
PhysicsEdit FinishSoftStroke(wem::Document& document, u32 model, wem::ProfileId profile, u32 body,
                             PhysicsState before, u32* unbaked = nullptr);

} // namespace whiteout::flakes::edit

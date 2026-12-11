#pragma once

// ============================================================================
// The Workshop's Fracture on a document (EDIT_MODE_FRACTURE_DESIGN.md §8, §9):
// the physics of a break `geom::fracture::BreakModel` made -- a hull body per
// piece, one rig, the blast's field and the clip's keys. Each works on any
// document, so the draft and Create share them.
//
// The physics is the Physics workspace's own: Follows bodies in an Animated
// rig, dropped by its *Ragdoll now* key, a static piece ignoring the drop, and
// a radial field pulsed in the blast clip on the fracture's own Local channel.
// A staggered release (EDIT_MODE_FRACTURE_NEXT_DESIGN.md §4.2) keys each
// piece's own switch at its time instead of the rig's drop, and a *None* push
// makes no field. The whole mesh drawn until the start (§11) is two section
// gates, keyed in the same clip.
//
// Device-free, as physics_forces.h is.
// ============================================================================

#include "edit/fracture_settings.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/fracture/fracture.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The physics settings of a fracture: §8's blast and §9's bodies.
struct FracturePhysics {
    std::string name;            ///< The rig's; the field is `<name>_Blast`.
    u32 material = 3;            ///< A StarCraft II preset: Rock.
    u32 hullPoints = 16;
    bool splitHollow = true;
    std::vector<u8> statics;     ///< Per piece, 1 to stay: *Static*.
    Vector3f centre{0, 0, 0};    ///< The blast's, model space.
    f32 strength = 10.0f;        ///< In g of the game's gravity.
    f32 radius = 1.0f;
    f32 length = 0.1f;           ///< The pulse, seconds.
    /// The blast clip: none takes the first Death, or adds a 3 s one.
    u32 clip = wem::kInvalidIndex;
    f32 at = 0.0f;               ///< Seconds into the clip.
    /// The pieces' time against the clip's once they let go: the pulse and a
    /// staggered release are keyed this much longer in the clip.
    f32 timeScale = 1.0f;
    f32 clipSeconds = 0.0f;      ///< The clip at least this long; 0 keeps it.
    bool decayFollows = true;    ///< *Debris stays down in Decay clips*.
    FracturePush push = FracturePush::Blast;
    FractureRelease release = FractureRelease::AllAtOnce;
    f32 over = 1.0f;             ///< A staggered release's time, seconds.
    f32 loosen = 0.0f;           ///< Each hull this share smaller than its piece.
    /// The recipe's own, which the physics does not read: whether the
    /// fracture made its filling's material.
    bool fillingMade = false;
    /// *Before the start* as chosen, for the recipe, and as it stands for these
    /// targets (`WholeBefore`): the whole meshes drawn until the start.
    FractureBefore before = FractureBefore::Pieces;
    bool wholeBefore = false;
    /// The model's own ragdoll is cut with the skeleton (NEXT §12.5).
    bool cutRagdoll = false;
};

/// What `BuildFracturePhysics` made.
struct FracturePhysicsMade {
    /// Per piece, the body on its bone: its hull, or the part of the model's
    /// ragdoll that stands there; 0 for none.
    std::vector<u32> bodies;
    /// The ragdoll cut (NEXT §12.5): every part made, each one's piece, the
    /// joints stated again between them, and how many of the model's joints
    /// are in no piece: the ones a cut parted.
    std::vector<u32> parts;
    std::vector<u32> partPieces;
    std::vector<u32> joints;
    u32 severed = 0;
    u32 rig = 0;                 ///< The rig's id.
    u32 field = wem::kInvalidNode;
    u32 clip = wem::kInvalidIndex;
    bool clipMade = false;
    u8 channel = 0;              ///< The Local bit the field and the pieces share.
    /// Per piece, when it lets go, seconds after the start (`ReleaseTimes`).
    std::vector<f32> releases;
    /// The swap's gates (`FractureSwap`), or none.
    u32 wholeGate = wem::kInvalidNode;
    u32 piecesGate = wem::kInvalidNode;
};

/// The earliest a fracture's start is keyed, milliseconds: past the clip's
/// first frame, which a bake may hold before the clip (`FractureKeys`).
inline constexpr u32 kFractureFirstMs = 17;

/// The time scale's reach: a tenth of real time to four times it.
inline constexpr f32 kFractureTimeScaleMin = 0.1f;
inline constexpr f32 kFractureTimeScaleMax = 4.0f;

/// The polytope margin the host pads every hull with (Snowball's
/// `polytope.h`), 0.01 m, in @p document's model units.
f32 PolytopeMargin(const wem::Document& document);

/// The lowest Local channel bit no force field of @p model uses, or 0 when
/// every one is taken.
u8 FreeLocalChannel(const wem::Model& model);

/// What `CutRagdoll` made of the model's own bodies.
struct RagdollCut {
    std::vector<u32> parts;   ///< The bodies stated again on the pieces' copies.
    std::vector<u32> pieces;  ///< Per part, its piece.
    std::vector<u32> sources; ///< Per part, the model's body it is a part of.
    std::vector<u32> joints;  ///< The joints stated again between them (`JoinRagdoll`).
    u32 severed = 0;          ///< Joints of the model's that are in no piece.
    /// Per piece, the part on its own bone, or 0: such a piece needs no hull.
    std::vector<u32> rooted;
    /// Per piece, the model's bodies on a bone above the piece's own whose
    /// skin it holds: its hull stands in for them.
    std::vector<std::vector<u32>> stands;
    /// A piece and a joint of the model's it holds: skin of both its bodies,
    /// and its pivot on the piece's side of the cut.
    std::vector<std::pair<u32, u32>> wanted;
    /// Per made mesh of the break and vertex, 1 where a part carries it.
    std::vector<std::vector<u8>> carried;
};

/// The model's own ragdoll, cut along with its skeleton (NEXT §12.5). A body
/// carries the skin on its bone and on the bones under it down to the next
/// body. Each one the model has, a member of a rig that can run and no
/// fracture's, is stated again for every piece that holds skin it carried, on
/// the piece's copy of its bone. A shape that reaches past a plane the skin
/// stops at is cut there, to a hull on the skin's side, and one with a
/// twentieth of it left is dropped. A piece that has no copy of the bone, the
/// bone being above its own, is a fragment of what the body carried: it is
/// hulled as any piece is (`FractureBodies`), and its hull stands in for the
/// body.
///
/// A joint is where its pivot is. Skin a body carried on the far side of the
/// plane from the joint that held that body is a stub: it has a part only
/// when it holds something on its own side, a joint to a body with skin
/// there (the ring of upper-arm skin on a forearm cut off above the elbow),
/// and that part is the hull of the skin itself where too little of the shape
/// is left. Any other stub has none, and rides its bone, rigid with the piece.
///
/// And a piece is one thing: of its parts, those the body on its own bone
/// holds by joints are made, and no others. A forearm the cut left one solid
/// with a body's lower half, where the arm lay in the body, with no joint to
/// that half's pelvis, has no bodies: it rides its bones, rigid with the
/// half. Where the piece's own bone has no body, the joined parts that carry
/// the most of the piece are the ones made.
///
/// The parts follow their bones until the fracture starts, on its channels,
/// a static piece's ignoring the drop. The model's own bodies and joints stay
/// as they are, for every other clip.
RagdollCut CutRagdoll(wem::Document& document, u32 model, const wem::geom::fracture::FractureResult& broken,
                      const FracturePhysics& physics, u8 channel);

/// The model's joints stated again for @p cut's parts, once the pieces'
/// @p bodies are made: each of `wanted` whose piece has both its bodies, a
/// part or the hull that stands in for one, so a cut between them parts it.
/// A hull that stands in takes the body's material and drag, and holds the
/// joint where the body did.
void JoinRagdoll(wem::Document& document, u32 model, std::span<const u32> bodies, RagdollCut& cut);

/// One Follows body per piece of @p broken, on its bone: a convex hull of at
/// most `hullPoints` of its points, shrunk about its middle by `loosen`, its
/// planes moved in by the polytope margin, a hollow piece split into up to
/// four hulls (§9.3); the preset,
/// *Ignores ragdoll start* on a static piece, the fracture's channel and
/// World Explosion, `sc2.stackable`. Returns their ids, by piece.
///
/// A piece that kept its skin (NEXT §12.3) is hulled as it stands when the
/// start comes in @p clip, not as it was bound: the shape its bone carries
/// from then on. Its hull keeps to its own side of each plane it was cut
/// along, so two halves do not start inside each other.
///
/// With @p cut, a piece whose own bone a part of the model's ragdoll stands
/// on has that part for its body and no hull; any other is hulled over the
/// points no part carries.
std::vector<u32> FractureBodies(wem::Document& document, u32 model,
                                const wem::geom::fracture::FractureResult& broken,
                                const FracturePhysics& physics, u8 channel, u32 clip = wem::kInvalidIndex,
                                const RagdollCut* cut = nullptr);

/// The rig holding @p bodies: Animated, named @p name. Returns its id.
u32 FractureRig(wem::Document& document, u32 model, std::span<const u32> bodies, const std::string& name);

/// The push: a radial sphere field fading to its edge, at rest strength 0, a
/// root node at the centre on Local @p channel. Returns its node, or none for
/// a *None* push.
u32 FractureField(wem::Document& document, u32 model, const FracturePhysics& physics, u8 channel);

/// When each piece lets go (NEXT §4.2), seconds after the start. All at once:
/// 0. Else `over` times its place among the dynamic pieces, by lowest point
/// (*Bottom up*), by highest (*Top down*) or by distance from the centre
/// (*Outward*). A static piece's is 0.
std::vector<f32> ReleaseTimes(const wem::Document& document, u32 model,
                              const wem::geom::fracture::FractureResult& broken, const FracturePhysics& physics);

/// The blast clip: @p physics' clip, else the model's first Death, else a 3 s
/// "Death" added; lengthened to `clipSeconds` when that is longer. @p made
/// says whether it was added.
u32 FractureClip(wem::Document& document, u32 model, const FracturePhysics& physics, bool* made);

/// When @p physics' start is keyed in @p clip, milliseconds: its `at`, but
/// never the clip's first frame, which a bake may hold before the clip (the
/// pieces would have fallen before it began), and never past its end.
u32 FractureStartMs(const wem::Document& document, u32 clip, const FracturePhysics& physics);

/// @p physics' time scale as its keys and bake take it: clamped, and 1 where
/// the game runs the physics itself (StarCraft II).
f32 FractureTimeScale(const wem::Document& document, const FracturePhysics& physics);

/// In @p clip: the rig's *Ragdoll now* from the start, or with a staggered
/// release each dynamic piece's own switch at its time of @p releases, by
/// piece as @p bodies is; the field's pulse, which lasts until the last piece
/// has let go. The clip is set up for the bake (*Plays* Once, *Comes from*
/// Auto, floor Grid, 60 steps) unless it has settings, and the Decay clips set
/// to come from it. Each of @p parts, a ragdoll's cut with the skeleton, lets
/// go with its piece of @p partPieces.
void FractureKeys(wem::Document& document, u32 model, u32 clip, u32 rig, u32 field, std::span<const u32> bodies,
                  std::span<const f32> releases, const FracturePhysics& physics, std::span<const u32> parts = {},
                  std::span<const u32> partPieces = {});

/// Whether @p mesh is skinned to more than one bone: rigid pieces cannot
/// follow it, and open where it bends.
bool SkinnedAcross(const wem::Mesh& mesh);

/// Whether @p document's game writes a section's gate: Warcraft III as a
/// geoset's alpha, StarCraft II as a batch's own. The others draw a gated
/// section always, so there the pieces draw in every clip.
bool GatesWritten(const wem::Document& document);

/// Whether @p settings draw the whole meshes until the start (NEXT §11): as
/// chosen, or for *Auto* when a target is skinned to several bones; never
/// where the game writes no gate. Pieces that keep their skin (§12.3) draw as
/// the whole mesh does but at the rim of a cut, so *Auto* is the same for them.
bool WholeBefore(const wem::Document& document, u32 model, const FractureSettings& settings);

/// How many physics bodies of @p model, none of them a fracture's, ride a bone
/// that @p settings' targets are bound to: a ragdoll the model has already,
/// which the skeleton cut can take with it (NEXT §12.5).
u32 BodiesOnTargets(const wem::Document& document, u32 model, const FractureSettings& settings);

/// The places piece @p piece of @p broken is known by (§7.3), which say
/// whether it is static across a break made again: the seeds whose cells it
/// fills. A Whole target's piece has none, and a @p sliced one shares its
/// region with whatever else a plane did not part from it there: each is
/// known by its own middle.
std::vector<Vector3f> PiecePlaces(const wem::geom::fracture::FractureResult& broken, u32 piece, bool sliced);

// ---- Slices' planes (NEXT §12.1) ------------------------------------------------

/// @p plane as the cut takes it.
wem::geom::fracture::SlicePlane SliceOf(const FracturePlane& plane);

/// A plane facing @p normal through the middle of the box from @p low to
/// @p high, wide enough to cut all of it.
FracturePlane PlaneAcross(const Vector3f& low, const Vector3f& high, const Vector3f& normal);

/// @p plane's sides made long enough to hold all the box has of it from where
/// it stands: @p width, @p height or both.
void ReachAcross(FracturePlane& plane, const Vector3f& low, const Vector3f& high, bool width, bool height);

/// @p count planes facing @p normal, spread evenly across the box and each
/// wide enough to cut all of it; then each moved by up to @p jitter (0..1) of
/// half a gap and leaned by up to @p tilt radians, by @p seed.
std::vector<FracturePlane> SpreadPlanes(const Vector3f& low, const Vector3f& high, const Vector3f& normal, u32 count,
                                        f32 jitter, f32 tilt, u32 seed);

/// The swap (NEXT §11), when `physics.wholeBefore`: each target's whole mesh
/// drawn again behind one gate and its pieces behind another, two helpers at
/// the root named "<name>_Whole" and "<name>_Pieces". Their visibility is
/// keyed in @p clip to change hands at the start, and in the clips that come
/// from it to stay with the pieces; every other clip plays the gates' rests,
/// the whole mesh. A target with no whole mesh kept, or whose sections have a
/// gate of their own, is left as it is: its pieces draw in every clip.
void FractureSwap(wem::Document& document, u32 model, const wem::geom::fracture::FractureResult& broken, u32 clip,
                  const FracturePhysics& physics, FracturePhysicsMade& made);

/// The filling's own material in @p document (NEXT §5.2), named "<name>
/// Filling": a copy of the first target's material, or one over the document
/// texture @p settings names. Returns its slot, or `kInvalidIndex` when it
/// could not be made.
u32 MakeFillingMaterial(wem::Document& document, u32 model, const FractureSettings& settings);

/// Material @p slot taken out when nothing wears it, and what named a slot
/// after it renumbered. False when it stays.
bool DropFillingMaterial(wem::Document& document, u32 model, u32 slot);

/// A plain material of StarCraft's, lit, opaque and white, added to
/// @p document for *Colours* to draw the pieces in: an `.m3` batch draws
/// nothing without a material, so the tint colours this one. Its slot, or
/// `kInvalidIndex`.
u32 AddPlainPieceMaterial(wem::Document& document, u32 model, wem::ProfileId profile);

/// The clips a bake of fracture clip @p clip runs (§11.4): it, and the Decay
/// clips set up to come from it, in `BakeOrder`.
std::vector<u32> FractureBakeClips(const wem::Document& document, u32 model, u32 clip);

// ---- The journal half (§11) ------------------------------------------------------

/// The index into @p model's rigs of the fracture that made @p mesh (a piece
/// mesh, an inside mesh or a kept whole mesh), or `kInvalidIndex`.
u32 FractureOfMesh(const wem::Model& model, u32 mesh);
/// The same for @p node: a piece's bone, the helper or the blast's field.
u32 FractureOfNode(const wem::Model& model, u32 node);

/// Fracture @p rig (an index into the model's rigs) taken out of @p document
/// (§11.3): each whole mesh shown again in its target's place, or, with *Keep
/// the whole meshes* off or a whole mesh deleted by hand, the pieces rejoined
/// there; the inside meshes, nodes, bodies, rig, field and gates it made
/// deleted; the start's keys gone and the clips they baked unbaked; the filling material it
/// made deleted when nothing else wears it, unless @p keepFilling (an Update
/// breaks the meshes again into the same material). Each target keeps its
/// index. False when @p rig is no fracture.
bool Unfracture(wem::Document& document, u32 model, u32 rig, bool keepFilling = false);

/// The settings fracture @p rig was made with (§11.2), for a draft of what
/// `Unfracture` leaves: the recipe's break and start, the clip and an older
/// recipe's blast read back from its field and keys, and its static places.
FractureSettings SettingsOfFracture(const wem::Document& document, u32 model, u32 rig);

/// All of the above for @p broken, and the recipe on the rig from @p spec.
FracturePhysicsMade BuildFracturePhysics(wem::Document& document, u32 model,
                                         const wem::geom::fracture::FractureSpec& spec,
                                         const wem::geom::fracture::FractureResult& broken,
                                         const FracturePhysics& physics);

} // namespace whiteout::flakes::edit

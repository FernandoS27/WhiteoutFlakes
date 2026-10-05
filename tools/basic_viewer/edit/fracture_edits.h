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
    f32 clipSeconds = 0.0f;      ///< The clip at least this long; 0 keeps it.
    bool decayFollows = true;    ///< *Debris stays down in Decay clips*.
};

/// What `BuildFracturePhysics` made.
struct FracturePhysicsMade {
    std::vector<u32> bodies;     ///< Per piece, its body's id.
    u32 rig = 0;                 ///< The rig's id.
    u32 field = wem::kInvalidNode;
    u32 clip = wem::kInvalidIndex;
    bool clipMade = false;
    u8 channel = 0;              ///< The Local bit the field and the pieces share.
};

/// The polytope margin the host pads every hull with (Snowball's
/// `polytope.h`), 0.01 m, in @p document's model units.
f32 PolytopeMargin(const wem::Document& document);

/// The lowest Local channel bit no force field of @p model uses, or 0 when
/// every one is taken.
u8 FreeLocalChannel(const wem::Model& model);

/// One Follows body per piece of @p broken, on its bone: a convex hull of at
/// most `hullPoints` of its points, its planes moved in by the polytope
/// margin, a hollow piece split into up to four hulls (§9.3); the preset,
/// *Ignores ragdoll start* on a static piece, the fracture's channel and
/// World Explosion, `sc2.stackable`. Returns their ids, by piece.
std::vector<u32> FractureBodies(wem::Document& document, u32 model,
                                const wem::geom::fracture::FractureResult& broken,
                                const FracturePhysics& physics, u8 channel);

/// The rig holding @p bodies: Animated, named @p name. Returns its id.
u32 FractureRig(wem::Document& document, u32 model, std::span<const u32> bodies, const std::string& name);

/// The blast: a radial sphere field fading to its edge, at rest strength 0, a
/// root node at the blast's centre on Local @p channel. Returns its node.
u32 FractureField(wem::Document& document, u32 model, const FracturePhysics& physics, u8 channel);

/// The blast clip: @p physics' clip, else the model's first Death, else a 3 s
/// "Death" added; lengthened to `clipSeconds` when that is longer. @p made
/// says whether it was added.
u32 FractureClip(wem::Document& document, u32 model, const FracturePhysics& physics, bool* made);

/// In @p clip: the rig's *Ragdoll now* from the blast and the field's pulse;
/// the clip set up for the bake (*Plays* Once, *Comes from* Auto, floor Grid,
/// 60 steps) unless it has settings; the Decay clips set to come from it.
void FractureKeys(wem::Document& document, u32 model, u32 clip, u32 rig, u32 field,
                  const FracturePhysics& physics);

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
/// there; the inside meshes, nodes, bodies, rig and field it made deleted; the
/// blast's keys gone and the clips they baked unbaked. Each target keeps its
/// index. False when @p rig is no fracture.
bool Unfracture(wem::Document& document, u32 model, u32 rig);

/// The settings fracture @p rig was made with (§11.2), for a draft of what
/// `Unfracture` leaves: the recipe's break, the blast read back from its field
/// and keys, and its static places.
FractureSettings SettingsOfFracture(const wem::Document& document, u32 model, u32 rig);

/// All of the above for @p broken, and the recipe on the rig from @p spec.
FracturePhysicsMade BuildFracturePhysics(wem::Document& document, u32 model,
                                         const wem::geom::fracture::FractureSpec& spec,
                                         const wem::geom::fracture::FractureResult& broken,
                                         const FracturePhysics& physics);

} // namespace whiteout::flakes::edit

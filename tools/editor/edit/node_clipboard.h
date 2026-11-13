#pragma once

// ============================================================================
// Copy and Paste in Nodes and in Mesh: some nodes, or some meshes or the
// selected polygons of them, taken out of one model and put into this one or
// another, with their animation and, when the user says so, the materials and
// textures they draw with. A mesh brings the bones it is skinned to as the
// user picks: a bone of its own, copies of those bones, or this model's.
//
// What Copy takes is a document of its own, so the library's own passes run on
// it as they run on a donor (wem/scene_ops.h): a rescale into the target's
// units, a derive into the target's profiles, and the texture table appended
// and folded into the target's. One clipboard for the program, as the
// system's is: the hotkeys, the wheel, `node_paste` and `mesh_paste` fill and
// read the same.
//
// The paste is the in-model Copy's entry and the Materials workspace's adds,
// one group: textures, new global loops, slots, the nodes, then the meshes and
// their keys. Each is an append its own undo pops, so no new kind of entry is
// needed.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class EditSession;
struct ElementScope;
enum class MeshLevel : u8;

/// What Copy (Ctrl+C) holds.
struct NodeClipboard {
    /// One model holding the copied nodes and meshes, the slots, materials and
    /// textures their payloads and sections name, the channels keying them,
    /// and each animation of the source with only those keys and events,
    /// detached from the MDX timeline. A node whose parent stayed behind is a
    /// root here, at its own local; `parentWorld` says what that local was
    /// relative to. A mesh names its bones by their place among these nodes.
    wem::Document document;
    /// Per node: the parent it had when that one was not copied, by name and
    /// rest; empty and identity for a root of the source and under a copy.
    std::vector<std::string> parents;
    std::vector<wem::Transform> parentWorld;
    /// Per node, per link `ForEachNodeLink` walks: the node named outside the
    /// copy, which the paste finds again by name. Empty for none or a copy.
    std::vector<std::vector<std::string>> links;
    /// Where it came from: a paste back into the same model keeps every link
    /// as it was, by these indices, while they still name the same thing.
    u64 session = 0;
    u32 model = 0;
    std::vector<u32> sourceParents; ///< Per node; invalid for none.
    std::vector<u32> sourceSlots;   ///< Per slot of `document`.
    std::vector<u32> sourceTextures; ///< Per texture of `document`.
    std::vector<u32> sourceNodes;    ///< Per node.
    /// Per mesh: Copy in Mesh's. Its nodes are then the bones the meshes are
    /// skinned to and every node above them, which only `PasteBones::Copy`
    /// brings into another model.
    std::vector<u32> sourceMeshes;

    bool empty() const {
        return document.models.empty() ||
               (document.models.front().nodes.empty() && document.models.front().meshes.empty());
    }
    bool HasMeshes() const {
        return !document.models.empty() && !document.models.front().meshes.empty();
    }
    /// Whether the copied nodes draw with a material or a texture.
    bool UsesMaterials() const {
        return !document.textures.empty() || (!document.models.empty() && !document.models.front().materialSlots.empty());
    }
};

/// The program's clipboard.
NodeClipboard& SharedNodeClipboard();

/// Exactly @p nodes of @p model — not their subtrees, as Copy in place takes
/// them — from the document of session @p session. Empty when none exists.
NodeClipboard CopyNodesToClipboard(const wem::Document& document, u32 model, const std::vector<u32>& nodes,
                                   u64 session);

/// @p nodes of @p session's model onto the program's clipboard; false, the
/// clipboard as it was, when none exists.
bool CopyToClipboard(const EditSession& session, const std::vector<u32>& nodes);

/// One mesh as Copy in Mesh takes it: the one it came from, and the mesh whole
/// or its selected polygons alone.
struct CopiedMesh {
    u32 source = wem::kInvalidIndex;
    wem::Mesh mesh;
};

/// @p meshes of @p model, with the bones they are skinned to and every node
/// above those, so a copy of the chains moves them as the originals did. Empty
/// when none has a face.
NodeClipboard CopyMeshesToClipboard(const wem::Document& document, u32 model, std::vector<CopiedMesh> meshes,
                                    u64 session);

/// Copy in Mesh onto the program's clipboard: the selected meshes at the Mesh
/// level, the selected polygons at the Polygon level, each mesh's apart. False,
/// the clipboard as it was, at another level or with none.
bool CopyToClipboard(const ElementScope& scope, MeshLevel level);

/// Whether a paste of @p clip into model @p model of session @p session has a
/// question to ask first: another model, and materials to bring or bones to
/// skin meshes to.
bool PasteAsks(const NodeClipboard& clip, u64 session, u32 model);

/// What the paste does with the materials and textures the nodes use, in
/// another model (the same one keeps them all).
enum class PasteMaterials : u8 {
    Copy, ///< Brought: a texture this model already has is shared, a slot is new.
    Link, ///< Left behind: each names this model's slot of the same name and
          ///< texture of the same file, or none where it has none.
};

/// How a paste into another model skins the meshes it brings; one back home
/// keeps them on the bones they had.
enum class PasteBones : u8 {
    NewBone, ///< A bone of its own for each mesh, at its middle, every vertex on it.
    Copy,    ///< The bones they are skinned to and every node above, copied with their keys.
    Assign,  ///< Each of those bones swapped for one of this model's (`PasteOptions::assigned`).
};

struct PasteOptions {
    PasteMaterials materials = PasteMaterials::Copy;
    PasteBones bones = PasteBones::Copy;
    /// Assign's: per node of the clipboard, this model's bone its weights go
    /// to. A weight on a node given none is dropped.
    std::vector<u32> assigned;
};

/// The nodes of @p clip its meshes name, ascending: Assign's rows.
std::vector<u32> MeshBones(const NodeClipboard& clip);

/// Assign's first answer, per node of @p clip: this model's bone of the same
/// name, else the one nearest where it stood; invalid when it has none.
std::vector<u32> GuessBones(const NodeClipboard& clip, const wem::Document& document, u32 model);

/// The question's first answer: Assign when each bone the meshes name has one
/// of its name here, else Copy.
PasteBones DefaultBones(const NodeClipboard& clip, const wem::Document& document, u32 model);

/// What the question says before the paste.
struct PasteReview {
    u32 nodes = 0;
    u32 meshes = 0;
    u32 slots = 0;
    u32 textures = 0;
    /// Of those, the ones this model already has: a texture of the same file,
    /// a slot of the same name.
    u32 texturesHere = 0;
    u32 slotsHere = 0;
};

PasteReview ReviewPaste(const NodeClipboard& clip, const wem::Document& document, u32 model);

struct PasteOutcome {
    bool ok = false;
    /// A localisation key when nothing was pasted.
    const char* refusal = nullptr;
    /// The nodes made: the pasted ones, or a mesh's copied bones or new one.
    std::vector<u32> made;
    std::vector<u32> meshes;
    u32 slots = 0;
    u32 textures = 0;
    u32 loops = 0;
    /// Nodes of a kind no profile of the model carries, made helpers.
    u32 demoted = 0;
    /// Sub-tracks and events whose animation the model has none of the name
    /// of, left behind.
    u32 keysLeft = 0;
    /// Material and texture links `Link` found nothing for, left unset.
    u32 unlinked = 0;
};

/// @p clip pasted into @p session's model as one undo step, the new nodes
/// selected, or a mesh copy's new meshes. A copied root hangs from this
/// model's node of its parent's name, else from the root, where it stood in
/// its own; keys land in the animation of the same name (a global loop in one
/// of the same length, made when there is none) and what runs past that one's
/// end is cut. Into another game's units, profiles and node kinds as the Scene
/// Merger brings a model. Refused between a pivot rig and an explicit one
/// when it brings nodes.
PasteOutcome Paste(EditSession& session, const NodeClipboard& clip, const PasteOptions& options);

/// `Paste` with @p materials, and a mesh copy's bones copied.
PasteOutcome PasteNodes(EditSession& session, const NodeClipboard& clip, PasteMaterials materials);

} // namespace whiteout::flakes::edit

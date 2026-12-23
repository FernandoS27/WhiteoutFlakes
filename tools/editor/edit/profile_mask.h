#pragma once

// ============================================================================
// The profile masks of nodes and meshes: which profiles hold a node and draw a
// mesh (`wem::Node::profiles`, `wem::MeshSection::profiles`). A profile outside
// a node's mask writes it as a helper when a node under it is inside, and not
// at all otherwise (`wem::NodePresenceIn`); a mesh outside it is not written.
// The editor shows the drawn profile the way its file will hold it, so a node
// or mesh outside the mask is neither drawn, picked nor listed there.
//
// One journal entry for a whole selection, each element's mask either side.
// Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/presence.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The bits that say "in @p profile" for a document edited as it. A profile
/// drawn as another (`Generic`, drawn as Reforged) writes both when the
/// document does not carry the other one: the view reads the drawn profile's
/// bit, and nothing else writes it.
wem::ProfileMask ProfileMaskBits(const wem::Document& document, wem::ProfileId profile);

struct ProfileMaskEdit {
    struct NodeMask {
        u32 node = wem::kInvalidNode;
        wem::ProfileMask before = wem::kAllProfiles;
        wem::ProfileMask after = wem::kAllProfiles;
    };
    struct SectionMask {
        u32 mesh = wem::kInvalidIndex;
        u32 section = 0;
        wem::ProfileMask before = wem::kAllProfiles;
        wem::ProfileMask after = wem::kAllProfiles;
    };
    std::vector<NodeMask> nodes;
    std::vector<SectionMask> sections;

    bool empty() const {
        return nodes.empty() && sections.empty();
    }
};

/// @p bits set (@p on) or cleared on every node of @p nodes in @p model. Empty
/// when none changed.
ProfileMaskEdit SetNodeProfiles(wem::Document& document, u32 model, std::span<const u32> nodes,
                                wem::ProfileMask bits, bool on);

/// The same for every section of every mesh of @p meshes.
ProfileMaskEdit SetMeshProfiles(wem::Document& document, u32 model, std::span<const u32> meshes,
                                wem::ProfileMask bits, bool on);

/// Each mask back to one side of @p edit. Inline, as every step's journal
/// half is, so whatever links the journal links this.
inline void WriteProfileMasks(wem::Document& document, const ProfileMaskEdit& edit, u32 model,
                              bool forward) {
    if (model >= document.models.size())
        return;
    wem::Model& owner = document.models[model];
    for (const ProfileMaskEdit::NodeMask& entry : edit.nodes)
        if (entry.node < owner.nodes.size())
            owner.nodes.nodes[entry.node].profiles = forward ? entry.after : entry.before;
    for (const ProfileMaskEdit::SectionMask& entry : edit.sections)
        if (entry.mesh < owner.meshes.size() && entry.section < owner.meshes[entry.mesh].sections.size())
            owner.meshes[entry.mesh].sections[entry.section].profiles = forward ? entry.after : entry.before;
}

inline void Undo(wem::Document& document, const ProfileMaskEdit& edit, u32 model) {
    WriteProfileMasks(document, edit, model, false);
}

inline void Redo(wem::Document& document, const ProfileMaskEdit& edit, u32 model) {
    WriteProfileMasks(document, edit, model, true);
}

/// Whether @p profile draws @p mesh: a section of it, or a mesh with none.
inline bool MeshDrawnIn(const wem::Mesh& mesh, wem::ProfileId profile) {
    if (mesh.sections.empty())
        return true;
    for (const wem::MeshSection& section : mesh.sections)
        if (wem::SectionDrawnIn(section, profile))
            return true;
    return false;
}

/// What @p profile leaves out of @p model: every mesh with a section it does not
/// draw, and every node it does not hold, in the tree's order. A removed node and
/// an IK goal or pole, which no file holds, are neither.
struct LeftOutOfProfile {
    struct LeftNode {
        u32 node = wem::kInvalidNode;
        bool helper = false; ///< Written as one, for a node under it that is held.
    };
    std::vector<u32> meshes;
    std::vector<LeftNode> nodes;

    usize count() const {
        return meshes.size() + nodes.size();
    }
};
LeftOutOfProfile LeftOutOf(const wem::Document& document, u32 model, wem::ProfileId profile);

/// How many of @p profile's bits @p masks hold: all, some or none, for a
/// checkbox standing for several elements at once.
enum class MaskShare : u8 { None, Some, All };
MaskShare ShareOf(std::span<const wem::ProfileMask> masks, wem::ProfileMask bits);

} // namespace whiteout::flakes::edit

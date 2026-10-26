#pragma once

// ============================================================================
// The Mesh workspace's edits (EDIT_MODE_MESH_DESIGN.md §6, §7): a mesh's own
// fields — colour, alpha, flags, name and level of detail — as one entry per
// gesture across every selected mesh, and a merge as one entry.
//
// The fields are compared as a struct of their own, never as whole sections:
// a section's bag keeps insertion order, and two orders are two bags (C11).
// The bag keys themselves are the MDX converter's (`geosetTint`,
// `geosetFlags`), so nothing here spells them.
//
// Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>

#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class IndexSelection;

// ---- A mesh's fields (§6) ----------------------------------------------------

/// What the form edits on one mesh, and nothing else.
struct MeshProps {
    wem::GeosetTint tint;
    wem::GeosetFlags flags;
    u16 selectionGroup = 0;
    /// The section's name and the mesh's, which `fromMdx` sets alike and the
    /// form writes alike.
    std::string name;
    /// 0, or `wem::kAllLods`: a document holds no other level (EDIT_MODE_MODELLING_DESIGN.md §8).
    u32 lodLevel = 0;

    bool operator==(const MeshProps&) const = default;
};

/// @p mesh's fields, read off its first section. A mesh with none reads the
/// defaults, which is what `toMdx` writes for it.
MeshProps CaptureMeshProps(const wem::Mesh& mesh);
/// Write @p props onto @p mesh (its first section, and the mesh's own name and
/// level of detail), in the import's representation.
void ApplyMeshProps(wem::Mesh& mesh, const MeshProps& props);

/// One gesture of the form, across every mesh it wrote.
struct MeshPropsEdit {
    struct Change {
        u32 mesh = wem::kInvalidIndex;
        MeshProps before;
        MeshProps after;
    };
    std::vector<Change> changes;

    bool empty() const {
        return changes.empty();
    }
};

/// What a gesture captures as it starts: each of @p meshes' fields, as `before`.
std::vector<MeshPropsEdit::Change> CaptureMeshPropsOf(const wem::Model& model,
                                                     const std::vector<u32>& meshes);
/// The entry for a gesture that started at @p captured: each mesh whose fields
/// moved since, with what they are now as `after`. Empty when none moved.
MeshPropsEdit MakeMeshPropsEdit(const wem::Model& model,
                                std::vector<MeshPropsEdit::Change> captured);
/// Write @p change onto each of @p meshes: what a field of the form does, live,
/// before the gesture's entry is made.
template <class Change>
void WriteMeshProps(wem::Model& model, const std::vector<u32>& meshes, Change change) {
    for (const u32 m : meshes) {
        if (m >= model.meshes.size())
            continue;
        MeshProps props = CaptureMeshProps(model.meshes[m]);
        change(props);
        ApplyMeshProps(model.meshes[m], props);
    }
}

void Undo(wem::Document& document, const MeshPropsEdit& edit, u32 model);
void Redo(wem::Document& document, const MeshPropsEdit& edit, u32 model);

// ---- Merge (§7) ---------------------------------------------------------------

/// Every mesh-axis referencer outside the meshes (WEM_DESIGN §5.12): what a
/// merge changes that its undo must put back.
struct MeshAxisState {
    struct Section {
        u32 channel = 0; ///< Index in the channel table.
        u32 mesh = wem::kInvalidIndex;
        u32 sub = 0;
    };
    struct Gate {
        u32 node = 0;
        u32 mesh = wem::kInvalidIndex;
    };
    struct Shape {
        u32 node = 0;
        std::vector<u32> sections;
    };
    /// A soft channel's body, as its `sub` holds it: a removal that takes a
    /// body's last mesh takes the body, and clears the subs that named it.
    struct SoftChannel {
        u32 channel = 0; ///< Index in the channel table.
        u32 sub = 0;
    };
    std::vector<Section> sections;
    std::vector<Gate> gates;
    std::vector<Shape> shapes;
    /// The soft bodies, which name meshes, parts of them and places on them.
    std::vector<wem::SoftBody> soft;
    std::vector<SoftChannel> softChannels;
};
MeshAxisState CaptureMeshAxis(const wem::Model& model);
void RestoreMeshAxis(wem::Model& model, const MeshAxisState& state);

/// One merge: the meshes that went in, the one that came out, and the axis on
/// either side. A merge removes meshes and renumbers the rest, so it is undone
/// by putting the inputs back where they were, not by an inverse.
struct MeshMergeEdit {
    std::vector<u32> meshes; ///< Every mesh merged, ascending, as numbered before.
    u32 keep = wem::kInvalidIndex;
    std::vector<wem::Mesh> before; ///< Parallel to `meshes`.
    wem::Mesh after;
    /// Old mesh -> new, `kInvalidIndex` for an absorbed one.
    std::vector<u32> meshRemap;
    MeshAxisState axisBefore;
    MeshAxisState axisAfter;

    bool empty() const {
        return meshRemap.empty();
    }
};

void Undo(wem::Document& document, const MeshMergeEdit& edit, u32 model);
void Redo(wem::Document& document, const MeshMergeEdit& edit, u32 model);

/// Why a merge of the selection is refused (§7.2), in the order it is asked.
enum class MergeRefusal : u8 {
    None,
    Count,    ///< Fewer than two meshes.
    Lod,      ///< One every-level mesh and one LOD 0 mesh.
    Sections, ///< A mesh of more than one section.
    Gate,     ///< Sections shown and hidden by different nodes.
    Vertices, ///< More than 65,536 vertices in the geoset `toMdx` would write.
    Groups,   ///< More than 256 bone sets, where the groups are the skin (v800).
    Palette,  ///< More than 256 bones in one palette.
    Other,    ///< WEM refused for a reason with no key of its own.
};
struct MergeCheck {
    MergeRefusal refusal = MergeRefusal::None;
    /// The count the refusal's message names: vertices, bone sets or bones.
    i32 count = 0;
};
/// The i18n key of @p refusal; empty for None.
const char* MergeRefusalKey(MergeRefusal refusal);

/// Whether the selection can be merged into its primary, asked before
/// anything is written: WEM's own refusals on a trial merge of a copy, then
/// what `toMdx` would say writing the result at @p targetVersion.
MergeCheck CanMerge(const wem::Document& document, u32 model, const IndexSelection& meshes,
                    wem::ProfileId profile, u32 targetVersion);

/// One line of the popup (§7.3): something an absorbed mesh carries that the
/// merge replaces with the primary's.
struct MergeDifference {
    enum class Kind : u8 { Material, Colour, Alpha, Hidden, Flags, Keyed, Links };
    u32 mesh = wem::kInvalidIndex;
    Kind kind = Kind::Material;
    u32 from = 0;   ///< Material: the absorbed mesh's slot.
    u32 to = 0;     ///< Material: the primary's.
    i32 count = 0;  ///< Keyed: animations keying it; Links: bones linked to it.
};
/// Every difference, absorbed mesh by absorbed mesh in index order. Empty when
/// the merge loses nothing — then there is no popup.
std::vector<MergeDifference> MergeDifferences(const wem::Document& document, u32 model,
                                              const IndexSelection& meshes);

/// The merge itself, into the selection's primary: the document changed, and
/// the entry that undoes it. Empty (document untouched) when WEM refuses.
MeshMergeEdit MergeMeshes(wem::Document& document, u32 model, const IndexSelection& meshes);

/// How many animations of @p model key a `Section` channel of @p mesh.
i32 AnimationsKeyingMesh(const wem::Document& document, u32 model, u32 mesh);

/// The geoset ids, through @p geosetsOfMesh, that the drawn file draws with no
/// material: a section with none or one out of range, and a geoset past its
/// mesh's sections. @p sectionsOfMesh (`DrawnFile::PartSections`) names the
/// section each geoset draws, since an `.m3` composite's further passes draw
/// one section again; a geoset it does not reach is its index. What the
/// editor's no-material colour is laid on.
std::vector<u32> GeosetsWithoutMaterial(const wem::Model& model,
                                        const std::vector<std::vector<u32>>& geosetsOfMesh,
                                        const std::vector<std::vector<u32>>& sectionsOfMesh);

// ---- Delete and Duplicate (§7.5) ---------------------------------------------

/// Some meshes taken out of one model, through `wem::RemoveMeshes` and the
/// §5.12 referencer table it walks.
///
/// Captured whole rather than inverted, for the reason `NodeGraphState` is
/// (node_edits.h): a removal renumbers every mesh after the first it takes, and
/// it ERASES the `Section` channels of the meshes that go along with every
/// sub-track that drove one. An erased channel has no inverse short of the rows
/// it held, so the rows are what is kept.
struct MeshRemoveEdit {
    std::vector<u32> meshes;       ///< Removed, ascending, as numbered before.
    std::vector<wem::Mesh> before; ///< Parallel to @ref meshes.
    /// Old mesh -> new, `kInvalidIndex` for one that went.
    std::vector<u32> meshRemap;
    /// A channel that went, at the index it held: put back in order, the table
    /// is the table it was.
    struct Channel {
        u32 at = 0;
        wem::AnimChannel channel;
    };
    std::vector<Channel> channels;
    /// And every sub-track that drove one, named by where it was.
    struct Track {
        u32 clip = 0;
        u32 container = 0;
        u32 at = 0;
        wem::SubTrack track;
    };
    std::vector<Track> tracks;
    MeshAxisState axisBefore;
    MeshAxisState axisAfter;

    bool empty() const {
        return meshes.empty();
    }
};

/// Removes @p meshes from `document.models[model]` and returns the entry that
/// puts them back. Empty -- and the document untouched -- when @p meshes is
/// empty or names one that is not there.
///
/// Deleting every mesh is allowed: a model with none is what a document being
/// built from nothing starts as, and Create is how it stops being that.
MeshRemoveEdit RemoveMeshes(wem::Document& document, u32 model, std::vector<u32> meshes);

void Undo(wem::Document& document, const MeshRemoveEdit& edit, u32 model);
void Redo(wem::Document& document, const MeshRemoveEdit& edit, u32 model);

// ---- Levels of detail (EDIT_MODE_MODELLING_DESIGN.md §8.2) --------------------

/// Whether @p a and @p b are the same setting, field by field.
bool SameLodExport(const wem::LodExport& a, const wem::LodExport& b);

/// The model's `LodExport`, before and after: what the Export dialog and the
/// Mesh level's LODs section write back (C12). It renumbers nothing.
struct LodExportEdit {
    wem::LodExport before;
    wem::LodExport after;

    bool empty() const {
        return SameLodExport(before, after);
    }
};

/// Sets model @p model's setting to @p after and returns the entry that undoes
/// it; empty (the document untouched) when it already holds it.
LodExportEdit SetLodExport(wem::Document& document, u32 model, const wem::LodExport& after);

void Undo(wem::Document& document, const LodExportEdit& edit, u32 model);
void Redo(wem::Document& document, const LodExportEdit& edit, u32 model);

} // namespace whiteout::flakes::edit

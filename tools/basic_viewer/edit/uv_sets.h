#pragma once

// ============================================================================
// The UV sets of a model (EDIT_MODE_UV_DESIGN.md §9.1): how many there are,
// which one each layer reads, and the two commands that change the answer.
//
// A set is four layers on every mesh (`uvN`, `uvSeamN`, `uvPinN`, `uvFreeN`)
// and a number every material layer may name. The two have to move together,
// which is why Add and Delete are one command each and not "add a layer" and
// "re-point a layer": a set deleted without re-pointing its readers is a model
// that samples a set that is not there.
//
// Sets are contiguous from zero and there are at most eight, which is what
// every writer can spell. `LayerUvSet` / `SetLayerUvSet` are the one place the
// three spellings of "which set" meet (MDX `coordId`, M3 `uvMapping`, the
// generic `TextureInput::uvSet`).
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/materials/material.h>

#include <memory>
#include <optional>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// `element_edits.h`'s: the session, its views and the offered meshes. Taken by
/// reference, so this header does not pull the whole command layer in.
struct ElementScope;

/// One material layer of one profile's set, as a thing to name in a refusal.
struct LayerRef {
    wem::ProfileId profile = wem::ProfileId::Generic;
    u32 material = wem::kInvalidIndex; ///< In that profile set's `materials`.
    u32 layer = wem::kInvalidIndex;

    bool valid() const {
        return material != wem::kInvalidIndex && layer != wem::kInvalidIndex;
    }
};

/// Which UV set @p layer of @p material reads, or nothing when it reads none:
/// a projection (M3's environment modes) names no set, and neither does a
/// layer past the material.
std::optional<u32> LayerUvSet(const wem::Material& material, u32 layer);

/// Points @p layer at @p set, in whichever spelling the material holds. False
/// when the layer reads no set at all, which is not a thing to re-point.
bool SetLayerUvSet(wem::Material& material, u32 layer, u32 set);

/// How many layers of @p material there are to ask about.
u32 LayerCountOf(const wem::Material& material);

/// The sets a normal map of @p model reads, ascending: a UV commit on one of
/// them moves the tangents (§6.1), and the Normals workspace builds them on
/// the first. Here, not with the UV commands, so reading it links none of them.
std::vector<u32> NormalMapSets(const wem::Document& document, u32 model);

/// Every layer of every material bound to @p model that reads @p set, in every
/// profile the document carries.
std::vector<LayerRef> ReadersOfSet(const wem::Document& document, u32 model, u32 set);

/// How many UV sets @p model holds: the widest contiguous run over its meshes,
/// which is what an exporter and the Materials slider both ask.
u32 UvSetCount(const wem::Model& model);

/// How many sets @p profile writes to a file (`ProfileDesc::maxUvSets`). A set
/// past this is an authoring set: it lives in the `.wem` and reaches no game.
u32 ExportedUvSets(wem::ProfileId profile);

/// How many of @p model's coordinates in @p set an `.m3` cannot hold: its
/// vertex keeps a coordinate as an `i16` of 1/2048, so one past [-16, 16) is
/// clamped on the way out (EDIT_MODE_SC2_PROFILE_PLAN.md S3.5).
u32 UvsPastM3Range(const wem::Model& model, u32 set);

/// Why a set could not be added or deleted. @ref key is the catalogue key of
/// the sentence to show; @ref reader names the layer that stands in the way
/// when one does.
struct UvSetRefusal {
    const char* key = nullptr;
    LayerRef reader;
    u32 set = 0;
};

/// The meshes and materials one set command rewrote (EDIT_MODE_UV_DESIGN.md
/// §11.1), as one journal entry.
struct UvSetEdit {
    struct MeshChange {
        u32 mesh = wem::kInvalidIndex;
        std::shared_ptr<const wem::Mesh> before;
        std::shared_ptr<const wem::Mesh> after;
    };
    /// A material re-pointed, by value: the whole material either side, as
    /// `TextureValueEdit::Rederived` does it.
    struct MaterialChange {
        wem::ProfileId profile = wem::ProfileId::Generic;
        u32 material = wem::kInvalidIndex;
        wem::Material before, after;
    };

    std::vector<MeshChange> meshes;
    std::vector<MaterialChange> materials;
    /// Textures a Transfer interned, at the end of the table, so undo pops
    /// them and redo pushes the same references back.
    std::vector<wem::TextureRef> textures;
    /// Which set the workspace should be looking at once the step has landed.
    u32 activeAfter = 0;

    bool empty() const {
        return meshes.empty() && materials.empty() && textures.empty();
    }
};

void Undo(wem::Document& document, const UvSetEdit& edit, u32 model);
void Redo(wem::Document& document, const UvSetEdit& edit, u32 model);

/// The meshes @p edit rewrites, ascending.
std::vector<u32> MeshesOf(const UvSetEdit& edit);

/// Adds a set to every mesh of the model: a copy of @p active's four layers,
/// so the new set starts as the one it was made from and a modeller can see
/// what changed. A mesh short of the model's set count is filled in first.
///
/// Refused at eight, which is the most any writer can spell.
std::optional<UvSetRefusal> AddUvSet(const ElementScope& scope, u32 active, UvSetEdit& out);

/// Removes @p set from every mesh and shifts the sets above it down, moving
/// every reader of them with it.
///
/// Refused when a layer still reads @p set -- the first such layer is named,
/// because "some material reads it" is not something anyone can act on -- and
/// refused for the last set, since a mesh with no UVs is not a thing this
/// workspace can make.
std::optional<UvSetRefusal> DeleteUvSet(const ElementScope& scope, u32 set, UvSetEdit& out);

} // namespace whiteout::flakes::edit

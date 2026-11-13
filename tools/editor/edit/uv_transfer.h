#pragma once

// ============================================================================
// Transfer (EDIT_MODE_UV_DESIGN.md §9.3): the paint of one UV set redrawn for
// another, and the layers that sampled it re-pointed at the result.
//
// Two halves, so a panel can say what will happen before anything does. The
// plan reads the model and the provider and names every image, every mesh and
// every reason to refuse; the run bakes each image through
// `geom::uv::TransferTexture`, writes it beside the document, and hands back one
// `UvSetEdit` that interns the new files and moves the layers onto them.
//
// Its own file rather than `uv_sets`: the run writes files and decodes images
// through the export layer, and `uv_sets.h` is in every edit test's include.
// ============================================================================

#include "edit/uv_sets.h"

#include <whiteout/models/wem/geometry/uv/transfer.h>
#include <whiteout/textures/texture.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {
namespace io {
class IContentProvider;
}
} // namespace whiteout::flakes

namespace whiteout::flakes::edit {

class EditSession;

/// One image to redraw.
struct UvTransferImage {
    u32 texture = wem::kInvalidIndex; ///< In `Document::textures`.
    /// A tangent-space normal map, which is re-expressed rather than copied.
    bool normal = false;
    ::whiteout::models::wem::geom::uv::NormalPacking packing =
        ::whiteout::models::wem::geom::uv::NormalPacking::None;
    bool wrapU = true;
    bool wrapV = true;
    std::shared_ptr<const ::whiteout::textures::Texture> decoded;
};

/// An image a layer samples that the transfer leaves alone, and why.
struct UvTransferSkip {
    u32 texture = wem::kInvalidIndex;
    const char* key = nullptr;
};

struct UvTransferPlan {
    u32 from = 0;
    u32 to = 1;
    /// The size to bake at; 0 is each image's own.
    u32 resolution = 0;
    /// Where the images are written, and what their paths are relative to.
    std::filesystem::path folder;
    std::vector<UvTransferImage> images;
    std::vector<UvTransferSkip> skipped;
    /// Every mesh that draws one of the images, ascending: the image is the
    /// unit, so a mesh left out would be a hole in the new picture.
    std::vector<u32> meshes;
    /// The first reason not to run, in the design's order, or null.
    const char* refusal = nullptr;
    /// The mesh a `no_set` refusal is about.
    u32 refusalMesh = wem::kInvalidIndex;
    /// The set a `strip` or `tiling` refusal is about.
    u32 refusalSet = 0;

    bool ok() const {
        return refusal == nullptr;
    }
};

/// Plans a transfer from set @p from to set @p to of the session's model.
///
/// @p folder is where the images will go: the document's own folder, or empty
/// when it has none, which is a refusal. @p provider decodes the images; null
/// skips them all as unreadable.
UvTransferPlan PlanTransfer(const EditSession& session, io::IContentProvider* provider,
                          const std::filesystem::path& folder, u32 from, u32 to, u32 resolution);

/// The bake, as a parameter so a test can count it. Empty is
/// `geom::uv::TransferTexture`.
using UvTransferBake = std::function<std::optional<::whiteout::textures::Texture>(
    std::span<const ::whiteout::models::wem::geom::uv::TransferMesh>,
    const ::whiteout::models::wem::geom::uv::TransferSource&,
    const ::whiteout::models::wem::geom::uv::TransferOptions&,
    ::whiteout::models::wem::geom::uv::TransferReport&)>;

struct UvTransferRun {
    /// A catalogue key when the run stopped, with the path it stopped on.
    const char* refusal = nullptr;
    std::string path;
    /// Every image's report, summed.
    ::whiteout::models::wem::geom::uv::TransferReport report;
    u32 images = 0;

    bool ok() const {
        return refusal == nullptr;
    }
};

/// Runs @p plan: bakes and writes each image, then fills @p out with the new
/// textures, the re-pointed materials and, when a normal map moved, the
/// tangents recomputed from the target set. The files stay on disk whatever
/// the journal later does with @p out, as any file an export wrote does.
UvTransferRun RunTransfer(const ElementScope& scope, const UvTransferPlan& plan, u32 padding,
                        UvSetEdit& out, const UvTransferBake& bake = {});

} // namespace whiteout::flakes::edit

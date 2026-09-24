#include "edit/uv_transfer.h"

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/material_edits.h"
#include "export/texture_io.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/ops.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/textures/png/writer.h>

#include <algorithm>
#include <map>
#include <set>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;
namespace tx = ::whiteout::textures;

/// How far past the tile a UV may sit and still be in it: a float written as
/// 1.0 and read back.
constexpr f32 kTileSlack = 1e-3f;

/// One texture a layer samples through an explicit set.
struct Sample {
    u32 texture = wem::kInvalidIndex;
    bool normal = false;
    bool wrapU = true;
    bool wrapV = true;
};

/// The textures @p layer of @p material samples, when it reads set @p set. The
/// three spellings again: a Reforged layer's typed sub-textures (its normal
/// slot is the normal map, its environment slot a projection that reads no
/// set), a classic layer's one texture, a generic layer's input.
std::vector<Sample> samplesOf(const wem::Document& document, const wem::Material& material, u32 layer,
                              u32 set) {
    std::vector<Sample> out;
    if (LayerUvSet(material, layer) != std::optional<u32>(set)) {
        return out;
    }
    // MDX keeps wrap on the texture, not the layer (flags 0x1 and 0x2).
    const auto textureWrap = [&](Sample s) {
        if (s.texture < document.textures.size()) {
            const u32 flags = document.textures[s.texture].flags;
            s.wrapU = (flags & 0x1u) != 0;
            s.wrapV = (flags & 0x2u) != 0;
        }
        return s;
    };
    if (const auto* mdx = std::get_if<wem::native::MdxMaterial>(&material.Native())) {
        const wem::native::MdxLayer& l = mdx->layers[layer];
        if (l.subTextures.empty()) {
            out.push_back(textureWrap(Sample{l.textureId, false}));
            return out;
        }
        for (const wem::native::MdxSubTexture& sub : l.subTextures) {
            if (sub.slot == wem::native::MdxSlotType::EnvironmentMap) {
                continue;
            }
            out.push_back(textureWrap(Sample{sub.textureId, sub.slot == wem::native::MdxSlotType::NormalMap}));
        }
        return out;
    }
    // Another game's block (M2, M3, D3) names its textures its own way and is
    // not a thing Edit Mode edits (C6): its layers are left where they are.
    if (material.hasNative()) {
        return out;
    }
    if (const auto* body = std::get_if<wem::CompositeBody>(&material.Common().body)) {
        if (layer < body->layers.size()) {
            const wem::CompositeLayer& l = body->layers[layer];
            if (l.input.hasTexture()) {
                out.push_back(Sample{l.input.texture, l.target == wem::SurfaceChannel::Normal,
                                     l.input.wrapU == wem::WrapMode::Repeat,
                                     l.input.wrapV == wem::WrapMode::Repeat});
            }
        }
    }
    return out;
}

/// Every material of @p model a section of @p mesh draws with, in any look of
/// any profile set: what "the mesh draws this image" is decided over.
std::vector<const wem::Material*> materialsOf(const wem::Model& model, const wem::Mesh& mesh) {
    std::vector<const wem::Material*> out;
    for (const wem::MeshSection& section : mesh.sections) {
        for (const wem::ProfileMaterialSet& set : model.profileSets) {
            if (section.materialSlot >= set.slotBindings.size()) {
                continue;
            }
            for (const u32 material : set.slotBindings[section.materialSlot].byLook) {
                if (material < set.materials.size()) {
                    out.push_back(&set.materials[material]);
                }
            }
        }
    }
    return out;
}

/// The file name a transferred image is written as: its own stem, the set it
/// was drawn for.
std::string outputName(const std::string& source, u32 to) {
    const std::size_t slash = source.find_last_of("/\\");
    std::string stem = slash == std::string::npos ? source : source.substr(slash + 1);
    if (const std::size_t dot = stem.find_last_of('.'); dot != std::string::npos) {
        stem.resize(dot);
    }
    if (stem.empty()) {
        stem = "texture";
    }
    return stem + "_uv" + std::to_string(to) + ".png";
}

} // namespace

UvTransferPlan PlanTransfer(const EditSession& session, io::IContentProvider* provider,
                          const std::filesystem::path& folder, u32 from, u32 to, u32 resolution) {
    UvTransferPlan plan;
    plan.from = from;
    plan.to = to;
    plan.resolution = resolution;
    plan.folder = folder;

    const wem::Document& document = session.Document();
    const u32 modelIndex = session.ModelIndex();
    if (modelIndex >= document.models.size()) {
        plan.refusal = "edit.uv.transfer.refused.no_images";
        return plan;
    }
    const wem::Model& model = document.models[modelIndex];

    // --- the images: every texture a layer reading `from` samples ---------------
    std::map<u32, Sample> sampled;
    for (const wem::ProfileMaterialSet& set : model.profileSets) {
        for (const wem::Material& material : set.materials) {
            for (u32 layer = 0; layer < LayerCountOf(material); ++layer) {
                for (const Sample& s : samplesOf(document, material, layer, from)) {
                    if (s.texture < document.textures.size()) {
                        sampled.emplace(s.texture, s);
                    }
                }
            }
        }
    }
    for (const auto& [texture, s] : sampled) {
        const wem::TextureRef& ref = document.textures[texture];
        if (ref.replaceableId != 0) {
            plan.skipped.push_back({texture, "edit.uv.transfer.skip.replaceable"});
            continue;
        }
        TextureDecode decoded;
        if (provider != nullptr) {
            decoded = ReadDecodedTexture(*provider, ContentRefOf(ref));
        }
        if (!decoded.texture.has_value()) {
            plan.skipped.push_back({texture, "edit.uv.transfer.skip.undecodable"});
            continue;
        }
        UvTransferImage image;
        image.texture = texture;
        image.normal = s.normal;
        image.wrapU = s.wrapU;
        image.wrapV = s.wrapV;
        tx::Texture texel = std::move(*decoded.texture);
        if (s.normal) {
            texel.setKind(tx::TextureKind::Normal);
            // A two-channel file decodes with nothing in blue; DXT5nm keeps x in
            // alpha. Either way the bake rebuilds z.
            const tx::PixelFormat format = texel.format();
            image.packing = format == tx::PixelFormat::BC5 || format == tx::PixelFormat::RG8
                                ? uv::NormalPacking::TwoChannel
                                : uv::NormalPacking::None;
        }
        image.decoded = std::make_shared<const tx::Texture>(std::move(texel));
        plan.images.push_back(std::move(image));
    }

    // --- the meshes: every one that draws an image ----------------------------
    std::set<u32> transferred;
    for (const UvTransferImage& image : plan.images) {
        transferred.insert(image.texture);
    }
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        bool draws = false;
        for (const wem::Material* material : materialsOf(model, model.meshes[m])) {
            for (u32 layer = 0; layer < LayerCountOf(*material) && !draws; ++layer) {
                for (const Sample& s : samplesOf(document, *material, layer, from)) {
                    draws = draws || transferred.count(s.texture) != 0;
                }
            }
        }
        if (draws) {
            plan.meshes.push_back(m);
        }
    }

    // --- the refusals, in the design's order ----------------------------------
    if (from == to) {
        plan.refusal = "edit.uv.transfer.refused.same";
        return plan;
    }
    const u32 highest = std::max(from, to);
    const char* layoutRefusal = nullptr;
    for (const u32 m : plan.meshes) {
        const wem::Mesh& mesh = model.meshes[m];
        if (geom::UvSetCount(mesh.attributes) <= highest) {
            if (plan.refusalMesh == wem::kInvalidIndex) {
                plan.refusalMesh = m;
            }
            continue;
        }
        wem::Mesh copy = mesh;
        if (!copy.hasConnectivity() && !copy.ensureConnectivity().ok()) {
            continue;
        }
        const uv::UvIslands islands = uv::BuildUvIslands(copy, to);
        for (u32 island = 0; island < islands.count && layoutRefusal == nullptr; ++island) {
            const uv::UvBounds b = uv::BoundsOf(copy, islands, island, to);
            if (b.empty) {
                continue;
            }
            const bool inside = b.low.x >= -kTileSlack && b.low.y >= -kTileSlack &&
                                b.high.x <= 1.0f + kTileSlack && b.high.y <= 1.0f + kTileSlack;
            if (inside) {
                continue;
            }
            // Wholly off the tile is an island parked in the staging strip;
            // across its edge is a layout that repeats the image.
            const bool off = b.high.x <= kTileSlack || b.low.x >= 1.0f - kTileSlack ||
                             b.high.y <= kTileSlack || b.low.y >= 1.0f - kTileSlack;
            layoutRefusal = off ? "edit.uv.transfer.refused.strip" : "edit.uv.transfer.refused.tiling";
        }
    }
    if (layoutRefusal != nullptr) {
        plan.refusal = layoutRefusal;
        plan.refusalSet = to;
        return plan;
    }
    if (plan.refusalMesh != wem::kInvalidIndex) {
        plan.refusal = "edit.uv.transfer.refused.no_set";
        return plan;
    }
    if (plan.images.empty()) {
        plan.refusal = "edit.uv.transfer.refused.no_images";
        return plan;
    }
    std::error_code error;
    if (folder.empty() || !std::filesystem::is_directory(folder, error)) {
        plan.refusal = "edit.uv.transfer.refused.no_folder";
        return plan;
    }
    return plan;
}

UvTransferRun RunTransfer(const ElementScope& scope, const UvTransferPlan& plan, u32 padding,
                        UvSetEdit& out, const UvTransferBake& bake) {
    UvTransferRun run;
    if (!plan.ok()) {
        run.refusal = plan.refusal;
        return run;
    }
    wem::Document& document = scope.session.Document();
    const u32 modelIndex = scope.session.ModelIndex();
    wem::Model& model = document.models[modelIndex];

    // The meshes the bake reads, with connectivity and their target islands:
    // a stacked target counts where two of its islands disagree.
    std::vector<wem::Mesh> views;
    std::vector<uv::UvIslands> islands;
    views.reserve(plan.meshes.size());
    islands.reserve(plan.meshes.size());
    for (const u32 m : plan.meshes) {
        wem::Mesh view = model.meshes[m];
        if (!view.hasConnectivity()) {
            view.ensureConnectivity();
        }
        views.push_back(std::move(view));
    }
    for (const wem::Mesh& view : views) {
        islands.push_back(uv::BuildUvIslands(view, plan.to));
    }

    // --- bake and write every image --------------------------------------------
    std::map<u32, std::string> newPath;
    std::set<std::string> names;
    bool movedNormal = false;
    for (const UvTransferImage& image : plan.images) {
        std::vector<uv::TransferMesh> entries;
        for (std::size_t i = 0; i < views.size(); ++i) {
            // Only the meshes that draw this image: a mesh drawing another one
            // would paint its layout over this picture.
            bool draws = false;
            for (const wem::Material* material : materialsOf(model, model.meshes[plan.meshes[i]])) {
                for (u32 layer = 0; layer < LayerCountOf(*material) && !draws; ++layer) {
                    for (const Sample& s : samplesOf(document, *material, layer, plan.from)) {
                        draws = draws || s.texture == image.texture;
                    }
                }
            }
            if (draws) {
                entries.push_back(uv::TransferMesh{&views[i], plan.from, plan.to, &islands[i]});
            }
        }
        uv::TransferSource source;
        source.image = image.decoded.get();
        source.wrapU = image.wrapU;
        source.wrapV = image.wrapV;
        source.srgb = image.decoded->isSrgb();
        source.packing = image.packing;
        uv::TransferOptions options;
        options.width = plan.resolution;
        options.height = plan.resolution;
        options.padding = padding;
        uv::TransferReport report;
        const std::optional<tx::Texture> baked =
            bake ? bake(entries, source, options, report) : uv::TransferTexture(entries, source, options, report);
        if (!baked.has_value()) {
            run.refusal = "edit.uv.transfer.refused.write";
            run.path = document.textures[image.texture].path;
            return run;
        }
        run.report.written += report.written;
        run.report.dilated += report.dilated;
        run.report.unmappedFaces += report.unmappedFaces;
        run.report.twiceDiffering += report.twiceDiffering;

        // A second image with the same stem gets a number rather than the
        // first one's file.
        std::string name = outputName(document.textures[image.texture].path, plan.to);
        for (u32 n = 2; names.count(name) != 0; ++n) {
            name = outputName(document.textures[image.texture].path, plan.to);
            name.insert(name.size() - 4, "_" + std::to_string(n));
        }
        names.insert(name);

        tx::png::Writer writer;
        const std::vector<u8> bytes = writer.write(*baked);
        const std::filesystem::path written = plan.folder / FsPathFromUtf8(name);
        if (bytes.empty() || !WriteFileCreatingDirs(written, bytes)) {
            run.refusal = "edit.uv.transfer.refused.write";
            run.path = PathToUtf8(written);
            return run;
        }
        const std::optional<std::string> relative = RelativeToModelFolder(written, plan.folder);
        newPath[image.texture] = relative.value_or(name);
        movedNormal = movedNormal || image.normal;
        ++run.images;
    }

    // --- intern the files at the end of the table -------------------------------
    std::map<u32, u32> newIndex;
    for (const auto& [texture, path] : newPath) {
        wem::TextureRef ref = document.textures[texture];
        ref.key = {};
        ref.path = path;
        ref.replaceableId = 0;
        newIndex[texture] = static_cast<u32>(document.textures.size());
        document.textures.push_back(ref);
        out.textures.push_back(std::move(ref));
    }

    // --- re-point every layer that sampled one, and move it onto `to` ------------
    for (wem::ProfileMaterialSet& set : model.profileSets) {
        for (u32 m = 0; m < set.materials.size(); ++m) {
            wem::Material& material = set.materials[m];
            const wem::Material before = material;
            bool touched = false;
            if (const auto* mdx = std::get_if<wem::native::MdxMaterial>(&material.Native())) {
                wem::native::MdxMaterial block = *mdx;
                for (u32 layer = 0; layer < block.layers.size(); ++layer) {
                    wem::native::MdxLayer& l = block.layers[layer];
                    if (l.coordId != plan.from) {
                        continue;
                    }
                    bool moved = false;
                    if (const auto it = newIndex.find(l.textureId); it != newIndex.end()) {
                        l.textureId = it->second;
                        moved = true;
                    }
                    for (wem::native::MdxSubTexture& sub : l.subTextures) {
                        if (const auto it = newIndex.find(sub.textureId); it != newIndex.end()) {
                            sub.textureId = it->second;
                            moved = true;
                        }
                    }
                    if (moved) {
                        l.coordId = plan.to;
                        touched = true;
                    }
                }
                if (touched) {
                    // Through the Materials command, which re-derives the
                    // common view from the block as every block edit does.
                    SetMaterialBlock(document, modelIndex, set.profile, m, block);
                }
            } else if (!material.hasNative()) {
                auto* body = std::get_if<wem::CompositeBody>(&material.MutableCommon().body);
                if (body == nullptr) {
                    continue;
                }
                for (wem::CompositeLayer& l : body->layers) {
                    if (l.input.mapping != wem::UVMappingMode::ExplicitUV || l.input.uvSet != plan.from) {
                        continue;
                    }
                    if (const auto it = newIndex.find(l.input.texture); it != newIndex.end()) {
                        l.input.texture = it->second;
                        l.input.uvSet = plan.to;
                        touched = true;
                    }
                }
            }
            if (touched) {
                out.materials.push_back(UvSetEdit::MaterialChange{set.profile, m, before, set.materials[m]});
            }
        }
    }

    // --- the tangents follow the set the normal map now reads -------------------
    if (movedNormal) {
        for (const u32 m : plan.meshes) {
            wem::Mesh& mesh = model.meshes[m];
            UvSetEdit::MeshChange change;
            change.mesh = m;
            change.before = std::make_shared<const wem::Mesh>(mesh);
            if (!mesh.hasConnectivity()) {
                mesh.ensureConnectivity();
            }
            geom::RecomputeTangents(mesh, plan.to);
            change.after = std::make_shared<const wem::Mesh>(mesh);
            out.meshes.push_back(std::move(change));
        }
    }
    out.activeAfter = plan.to;
    return run;
}

} // namespace whiteout::flakes::edit

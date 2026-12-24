// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "gltf_export.h"
#include "interchange_export.h"

#include "texture_codec.h"
#include "texture_io.h"

#include "io/wem/wem_export.h"
#include "whiteout/flakes/util/path_utf8.h"

#if WDX_ENABLE_D2R
#include "io/d2r/d2r_paths.h"
#endif

#include <whiteout/models/gltf/writer.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/textures/pbr_bake.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace fs = std::filesystem;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;
namespace gltf = ::whiteout::models::gltf;

/// The join key the library stamps on every image it emits: `wem:texture:<i>`
/// names document texture `i` (gltf_core.h).
constexpr std::string_view kImageTextureKey = "wem:texture:";

/// GLB chunks, and so the images packed into its binary buffer, align to 4.
constexpr std::size_t kGlbAlignment = 4;

/// The document texture index behind one glTF image, through its join key.
std::optional<u32> TextureBehindImage(const wem::Document& document, const gltf::Image& image) {
    if (image.name.rfind(kImageTextureKey, 0) != 0)
        return std::nullopt;
    const u32 index = static_cast<u32>(
        std::strtoul(image.name.c_str() + kImageTextureKey.size(), nullptr, 10));
    if (index >= document.textures.size())
        return std::nullopt;
    return index;
}

/// Names @p image after the map it holds, as its suggested file is, once the
/// join key has served: the name is what a reader of the file shows.
void NameForReaders(gltf::Image& image) {
    if (!image.uri.empty())
        image.name = image.uri.substr(0, image.uri.rfind('.'));
}

/// How each image's pixels have to be restated, from the slots that bind it. An
/// image a material also samples as colour or data keeps its pixels: rewriting
/// them for the normal binding would break the other.
std::vector<NormalPacking> NormalPackings(const gltf::Asset& asset, bool authoredXInAlpha) {
    std::vector<u8> normalUse(asset.images.size(), 0);
    std::vector<u8> otherUse(asset.images.size(), 0);
    const auto mark = [&](const gltf::TextureInfo& info, std::vector<u8>& use) {
        if (!info.present() || info.index >= asset.textures.size())
            return;
        const u32 source = asset.textures[info.index].source;
        if (source < use.size())
            use[source] = 1;
    };
    for (const gltf::Material& material : asset.materials) {
        mark(material.normalTexture, normalUse);
        mark(material.pbr.baseColorTexture, otherUse);
        mark(material.pbr.metallicRoughnessTexture, otherUse);
        mark(material.occlusionTexture, otherUse);
        mark(material.emissiveTexture, otherUse);
    }
    const NormalPacking packing = authoredXInAlpha ? NormalPacking::XInAlpha : NormalPacking::Auto;
    std::vector<NormalPacking> out(asset.images.size(), NormalPacking::None);
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (normalUse[i] != 0 && otherUse[i] == 0)
            out[i] = packing;
    }
    return out;
}

/// Which images a material binds as its metallic-roughness or occlusion map.
std::vector<u8> PackedMapUse(const gltf::Asset& asset) {
    std::vector<u8> use(asset.images.size(), 0);
    const auto mark = [&](const gltf::TextureInfo& info) {
        if (info.present() && info.index < asset.textures.size() && asset.textures[info.index].source < use.size())
            use[asset.textures[info.index].source] = 1;
    };
    for (const gltf::Material& material : asset.materials) {
        mark(material.pbr.metallicRoughnessTexture);
        mark(material.occlusionTexture);
    }
    return use;
}

/// @p ref as the PNG one glTF image holds. Diablo II Resurrected's packed map
/// keeps a glow mask in its alpha, which glTF reads nothing from and a reader
/// of Reforged's packing takes for where team colour lands: it goes cleared.
EncodedTexture EncodeImage(io::IContentProvider& provider, const wem::TextureRef& ref, NormalPacking packing,
                           bool packedMap) {
#if WDX_ENABLE_D2R
    if (packedMap && io::D2rIsCascPath(ref.path)) {
        TextureDecode decoded = ReadDecodedTexture(provider, ContentRefOf(ref));
        if (!decoded.texture)
            return {{}, decoded.problem};
        decoded.texture->format(tx::PixelFormat::RGBA8);
        const std::span<u8> texels = decoded.texture->mipData(0);
        for (std::size_t i = 3; i < texels.size(); i += 4)
            texels[i] = 0;
        return EncodePng(std::move(*decoded.texture), NormalPacking::None);
    }
#endif
    return EncodeAsPng(provider, ref, packing);
}

/// Append @p png to buffer 0 at the next aligned offset and point @p image at it.
void EmbedImage(gltf::Asset& asset, gltf::Image& image, const std::vector<u8>& png) {
    if (asset.buffers.empty()) {
        asset.buffers.emplace_back();
    }
    std::vector<u8>& bin = asset.buffers[0].data;
    while (bin.size() % kGlbAlignment != 0)
        bin.push_back(0);
    gltf::BufferView view;
    view.buffer = 0;
    view.byteOffset = static_cast<u32>(bin.size());
    view.byteLength = static_cast<u32>(png.size());
    bin.insert(bin.end(), png.begin(), png.end());
    asset.buffers[0].byteLength = static_cast<u32>(bin.size());
    asset.bufferViews.push_back(view);
    image.bufferView = static_cast<u32>(asset.bufferViews.size() - 1);
    image.mimeType = "image/png";
    image.uri.clear();
}

/// Resolve every image and either embed it in buffer 0 (`.glb`) or write it
/// beside the model (`.gltf`). A failure keeps the suggested URI — the file
/// still validates, and the name says what to drop in by hand.
///
/// A texture the surface bake wrote comes from @p baked instead of the provider,
/// since it names a file nobody has. Those are already in glTF's layout, normals
/// included, so only a texture read from a file is restated.
void ExportImages(const GltfExportRequest& request, const wem::Document& document,
                  const std::map<u32, BakedTexture>& baked, bool authoredXInAlpha,
                  gltf::Asset& asset, GltfExportReport& report) {
    const ExportSubject& subject = request.subject;
    const fs::path targetDir = subject.outPath.parent_path();
    const std::vector<NormalPacking> packings = NormalPackings(asset, authoredXInAlpha);
    const std::vector<u8> packed = PackedMapUse(asset);
    TextureExportCounters& counters = report.textures;
    const io::ExportProgress& progress = io::ProgressOr(subject.progress);
    progress.Begin(io::ExportStage::WritingTextures, static_cast<u32>(asset.images.size()));
    for (std::size_t imageIndex = 0; imageIndex < asset.images.size(); ++imageIndex) {
        progress.Step(static_cast<u32>(imageIndex));
        gltf::Image& image = asset.images[imageIndex];
        const std::optional<u32> index = TextureBehindImage(document, image);
        if (!index) {
            ++counters.failed;
            continue;
        }
        NameForReaders(image);
        EncodedTexture png{{}, "no provider"};
        if (const auto found = baked.find(*index); found != baked.end()) {
            png = EncodePng(found->second.texture, NormalPacking::None);
        } else if (subject.provider != nullptr) {
            png = EncodeImage(*subject.provider, document.textures[*index], packings[imageIndex],
                              packed[imageIndex] != 0);
        }
        if (!png) {
            report.diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                    "texture '" + wem::Describe(document.textures[*index]) +
                                        "' keeps its URI: " + png.problem);
            ++counters.failed;
            continue;
        }
        if (request.options.binary) {
            EmbedImage(asset, image, png.bytes);
        } else if (const fs::path outFile = targetDir / io::FsPathFromUtf8(image.uri);
                   !WriteFileCreatingDirs(outFile, png.bytes)) {
            report.diagnostics.warn(wem::DiagCode::Unspecified,
                                    "could not write '" + io::PathToUtf8(outFile) + "'");
            ++counters.failed;
            continue;
        }
        ++counters.exported;
    }
}

/// Write @p asset as `.glb`, or as `.gltf` with its buffer beside it. Empty on
/// success, otherwise why not.
std::string WriteAsset(gltf::Asset& asset, const fs::path& outPath, bool binary) {
    if (binary) {
        const std::vector<u8> bytes = gltf::Writer::ToGlb(asset);
        return WriteFileCreatingDirs(outPath, bytes) ? std::string()
                                                     : "could not write " + io::PathToUtf8(outPath);
    }
    // `.gltf` + `.bin`: the buffer needs a name for the JSON to reference.
    const std::string stem = io::PathToUtf8(outPath.stem());
    if (!asset.buffers.empty() && !asset.buffers[0].data.empty()) {
        asset.buffers[0].uri = stem + ".bin";
        asset.buffers[0].byteLength = static_cast<u32>(asset.buffers[0].data.size());
        const fs::path binPath = outPath.parent_path() / io::FsPathFromUtf8(stem + ".bin");
        if (!WriteFileCreatingDirs(binPath, asset.buffers[0].data))
            return "could not write " + io::PathToUtf8(binPath);
    }
    const std::string text = gltf::Writer::ToJsonText(asset);
    const std::span<const u8> json(reinterpret_cast<const u8*>(text.data()), text.size());
    return WriteFileCreatingDirs(outPath, json) ? std::string()
                                                : "could not write " + io::PathToUtf8(outPath);
}

} // namespace

std::string WriteMadeDocumentAsGlb(const wem::Document& document, wem::ProfileId profile,
                                   const std::map<u32, const tx::Texture*>& pixels, const fs::path& outPath,
                                   wem::Diagnostics& diagnostics) {
    const wem::GltfConverter converter;
    wem::Result<gltf::Asset> converted = converter.toGltf(document, profile);
    diagnostics.append(converted.diagnostics);
    if (!converted.ok())
        return "the glTF conversion refused; see the diagnostics";
    gltf::Asset asset = converted.take();
    for (gltf::Image& image : asset.images) {
        const std::optional<u32> index = TextureBehindImage(document, image);
        const auto found = index ? pixels.find(*index) : pixels.end();
        if (found == pixels.end() || found->second == nullptr)
            continue;
        NameForReaders(image);
        const EncodedTexture png = EncodePng(*found->second, NormalPacking::None);
        if (!png) {
            diagnostics.warn(wem::DiagCode::TextureUnresolved, "a picture of the GLB keeps its URI: " + png.problem);
            continue;
        }
        EmbedImage(asset, image, png.bytes);
    }
    return WriteAsset(asset, outPath, true);
}

GltfExportReport ExportModelAsGltf(const GltfExportRequest& request) {
    GltfExportReport report;
    const ExportSubject& subject = request.subject;
    const GltfExportOptions& options = request.options;

    InterchangeStaging staging;
    staging.textures = options.textures;
    staging.units = wem::LengthUnit::Metre; // glTF's own unit
    staging.bakePhysics = options.bakePhysics;
    staging.clothDetail = options.clothDetail;
    staging.bakeRuns = options.bakeRuns;
    staging.clips = options.clips;
    staging.teamColor = request.teamColor;
    StagedInterchange staged = StageInterchangeExport(subject, staging, report);
    if (!staged.document)
        return report;
    wem::Document& document = *staged.document;
    report.profile = staged.profile;

    const wem::GltfConverter converter;
    wem::Result<gltf::Asset> converted = converter.toGltf(document, report.profile);
    report.diagnostics.append(converted.diagnostics);
    if (!converted.ok()) {
        report.error = "the glTF conversion refused; see the diagnostics";
        return report;
    }
    gltf::Asset asset = converted.take();

    if (options.textures)
        ExportImages(request, document, staged.baked.baked, staged.authoredSc2, asset, report);
    if (io::ProgressOr(subject.progress).Cancelled()) {
        report.error = "the export was cancelled";
        return report;
    }

    io::ProgressOr(subject.progress).Begin(io::ExportStage::Writing);
    report.error = WriteAsset(asset, subject.outPath, options.binary);
    if (!report.error.empty())
        return report;

    report.ok = true;
    return report;
}

} // namespace whiteout::flakes

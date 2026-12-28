// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "interchange_export.h"
#include "pose_stage_physics.h"

#include "color_math.h"
#include "d3_surface_bake.h"
#include "sc2_passes.h"
#include "texture_bakes.h"
#include "texture_io.h"

#include "io/ow/ow_wem_maps.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "io/wem/wem_replaceables.h"
#include "renderer/profiles/sc2_heroes/sc2_team_colors.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/cross/m2_wc3_sequences.h>
#include <whiteout/models/wem/anim/crossing.h>
#include <whiteout/models/wem/anim/stage_bake.h>
#include <whiteout/models/wem/nodes/presence.h>
#include <whiteout/models/wem/physics/cloth_bake.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/soft_bake.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/textures/pbr_bake.h>
#include <whiteout/textures/png/writer.h>
#include <whiteout/textures/texture.h>

#include <algorithm>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

/// A stored z is never negative, so its blue sits at 128 or above on every
/// texel; a map whose blue averages below this never stored one.
constexpr u64 kStoredZMinimumBlueMean = 64;

/// @p texture's one channel spread to grey, opaque: what MTL's `map_Pr` and
/// `map_Pm` read out of a packed ORM.
void KeepChannel(tx::Texture& texture, wem::ImageChannel channel) {
    if (channel == wem::ImageChannel::All)
        return;
    texture.format(tx::PixelFormat::RGBA8);
    const std::size_t offset = channel == wem::ImageChannel::Red     ? 0
                               : channel == wem::ImageChannel::Green ? 1
                               : channel == wem::ImageChannel::Blue  ? 2
                                                                     : 3;
    std::span<u8> pixels = texture.mipData(0);
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        const u8 value = pixels[i + offset];
        pixels[i] = value;
        pixels[i + 1] = value;
        pixels[i + 2] = value;
        pixels[i + 3] = 255;
    }
}

/// A DXT5nm map filled the other way: red saturated and blue empty on nearly
/// every texel, x in alpha (Diablo II Resurrected's `_nrm`). A map that keeps
/// x in red never holds +1 there everywhere.
bool StoresXInAlpha(const tx::Texture& texture) {
    const std::span<const u8> pixels = texture.mipData(0);
    std::size_t filled = 0;
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4)
        filled += pixels[i] >= 250 && pixels[i + 2] <= 5 ? 1 : 0;
    const std::size_t texels = pixels.size() / 4;
    return texels != 0 && filled * 100 >= texels * 98;
}

} // namespace

void RestateNormal(tx::Texture& texture, NormalPacking packing) {
    if (packing == NormalPacking::None)
        return;
    if (packing == NormalPacking::Auto && StoresXInAlpha(texture))
        packing = NormalPacking::XInAlpha;
    if (packing == NormalPacking::XInAlpha) {
        if (std::optional<tx::Texture> restated =
                tx::pbr::ConvertNormalXInAlpha(texture, tx::pbr::NormalRestatement{}))
            texture = std::move(*restated);
        return;
    }
    const std::span<const u8> pixels = texture.mipData(0);
    u64 blue = 0;
    for (std::size_t i = 2; i < pixels.size(); i += 4)
        blue += pixels[i];
    if (!pixels.empty() && blue / (pixels.size() / 4) < kStoredZMinimumBlueMean)
        texture.expandNormal(tx::Channel::R, tx::Channel::G, tx::Channel::B);
}

EncodedTexture EncodePng(tx::Texture texture, NormalPacking packing) {
    EncodedTexture out;
    try {
        texture.format(tx::PixelFormat::RGBA8);
        RestateNormal(texture, packing);
        tx::png::Writer writer;
        out.bytes = writer.write(texture);
        if (out.bytes.empty())
            out.problem = "the PNG writer produced nothing";
    } catch (const std::exception& e) {
        out.bytes.clear();
        out.problem = e.what();
    }
    return out;
}

EncodedTexture EncodeAsPng(io::IContentProvider& provider, const wem::TextureRef& ref,
                           NormalPacking packing) {
    const std::optional<TextureFile> file = ReadTextureFile(provider, ContentRefOf(ref));
    if (!file)
        return {{}, "not readable"};
    TextureDecode decoded = DecodeTexture(file->bytes, file->extension);
    if (!decoded.texture)
        return {{}, decoded.problem};
    return EncodePng(std::move(*decoded.texture), packing);
}

StagedInterchange StageInterchangeExport(const ExportSubject& subject,
                                         const InterchangeStaging& options,
                                         ConversionReport& report) {
    StagedInterchange staged;
    if (subject.source == nullptr) {
        report.error = "no model to export";
        return staged;
    }

    // StarCraft II states a surface as specular + gloss + an exponent, and the
    // interchange formats as metallic-roughness or Phong over Reforged's
    // vocabulary. No slot reference crosses that: the maps have to be baked,
    // and Export to MDX's bake is the one measured against the engine.
    // Everything it crosses is pixels, so it runs only with textures on.
    const bool bakeSurface = options.textures && subject.provider != nullptr;
    io::WemExportOptions wemOptions;
    // The bake reads StarCraft II's standard material, which a Heroes-only
    // MADD has to be reversed into first, as Export to MDX does.
    wemOptions.retargetHeroesToStarCraft2 = bakeSurface;
    wemOptions.composedMedia = true;
    wemOptions.bakePhysics = options.bakePhysics;
    std::vector<std::shared_ptr<const wem::BakeRun>> bakeRuns = options.bakeRuns;
    std::map<u32, tx::Texture> media;
    staged.document = ConvertThroughWem(subject, wemOptions, report, options.clips, &bakeRuns, &media);
    if (!staged.document)
        return staged;
    wem::Document& document = *staged.document;
    const io::ExportProgress& progress = io::ProgressOr(subject.progress);
    if (!subject.modelName.empty())
        document.name = subject.modelName;
    // The formats know a texture by its file alone, as a print does.
    if (options.textures && wem::IsWc3(document.assetSource())) {
        io::NameReplaceableFiles(document, ReplaceablesOf(subject), subject.provider);
        for (wem::TextureRef& ref : document.textures)
            if (ref.replaceableId >= io::kFirstFileReplaceable && !ref.path.empty())
                ref.replaceableId = 0;
    }
    // The scale the geometry stands at is the one it was authored at; the
    // bake below derives Reforged materials and moves no vertex.
    const wem::ProfileId authored = document.defaultProfile;

    staged.authoredSc2 =
        document.carries(wem::ProfileId::Sc2) || document.carries(wem::ProfileId::Heroes);
    if (staged.authoredSc2) {
        KeepSc2CompositeBodies(document, report.diagnostics);
        LeaveOutSc2Effects(document, report.diagnostics);
    }
    if (bakeSurface && staged.authoredSc2 && !document.carries(wem::ProfileId::Wc3Reforged)) {
        progress.Begin(io::ExportStage::BakingTextures);
        // No interchange format has a team slot for a runtime to fill, so the
        // colour on screen is baked in: the palette entry the shading resolves
        // the swatch to, in linear light like the albedo it lerps.
        const Vector3f& swatch =
            renderer::profiles::sc2_heroes::ResolveSc2TeamColor(options.teamColor).diffuse;
        staged.baked = BakeSc2AsReforgedPbr(document, subject.provider,
                                            tx::pbr::NormalRestatement{}, report.diagnostics,
                                            Vector3f{color::SrgbToLinear(swatch.x),
                                                     color::SrgbToLinear(swatch.y),
                                                     color::SrgbToLinear(swatch.z)});
    }
    // What the source composed at run time crosses as pixels, as a bake's do.
    for (auto& [texture, pixels] : media)
        staged.baked.baked.insert_or_assign(texture, BakedTexture::BoxFiltered(std::move(pixels), tx::PixelFormat::RGBA8));
    SettleD3Looks(document);
    // A dyed Diablo III piece wears its dye only through a mask and a ramp no
    // interchange material has: it crosses as the recoloured map.
    if (options.textures && subject.provider != nullptr && document.carries(wem::ProfileId::Diablo3))
        BakeD3Dyes(document, subject.provider, staged.baked.baked, report.diagnostics);
    // A glow only a section's strength records (Diablo II Resurrected's).
    if (options.textures && subject.provider != nullptr)
        BakeOrmGlow(document, subject.provider, staged.baked.baked, report.diagnostics);
    if (options.textures)
        BakeOverwatchMaps(document, subject.provider, staged.baked.baked, {}, report.diagnostics);
    // A derive that failed leaves its profile declared with no materials behind
    // it, and the authored slots are better than none.
    const auto hasMaterials = [&](wem::ProfileId id) {
        return document.carries(id) &&
               std::any_of(document.models.begin(), document.models.end(),
                           [id](const wem::Model& model) { return model.setFor(id) != nullptr; });
    };

    // Export takes any carried profile (GLTF_DESIGN §2): Reforged wherever a
    // `.mdx` carries it or the bake above derived it, then the profile the
    // model was authored in. A `.mdx` declares classic first whenever one
    // material has a classic layer, so the default alone exported heroleonid as
    // its one alpha-hidden SD geoset — while the viewer draws any model with an
    // HD layer in HD, and PBR is Reforged's own vocabulary.
    staged.profile = options.profile && hasMaterials(*options.profile) ? *options.profile
                     : hasMaterials(wem::ProfileId::Wc3Reforged)       ? wem::ProfileId::Wc3Reforged
                     : hasMaterials(wem::ProfileId::Wc3Definitive)     ? wem::ProfileId::Wc3Definitive
                     : document.carries(document.defaultProfile)       ? document.defaultProfile
                     : !document.profiles.empty()                      ? document.profiles.front()
                                                                       : wem::ProfileId::Generic;

    // One skin profile and one geoset array, as every other game gets: an
    // interchange reader draws every mesh it is given (`io::KeepOneSet`).
    io::KeepOneSet(document, wem::ProfileId::Generic, 0, report.diagnostics);
    // The two animation passes every export takes (WEM_ANIMATION_RUNTIME_DESIGN.md
    // §6.1), in place, since this document is already the export's own copy:
    // an interchange reader plays one layer and slerps, so a layered or
    // StarCraft II clip is baked as `.mdx` gets it.
    StagePhysics bakePhysics;
    const wem::StageHooks bakeHooks = bakePhysics.Hooks();
    // The clips' physics first, as `PrepareWemExport` bakes it for `.mdx`
    // (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §8.6).
    if (const std::vector<u32> unbaked = wem::UnbakedPhysicsClips(document); !unbaked.empty()) {
        if (options.bakePhysics) {
            ::whiteout::models::cross::CrossM2Looping(document);
            wem::BakeExportWatch watch;
            io::WatchExportBake(progress, watch);
            const u32 count = wem::BakeForExport(document, &StagePhysics::OwnBakeHooks, bakeRuns, report.diagnostics,
                                                 &unbaked, 0, &watch);
            if (progress.Cancelled()) {
                report.error = "the export was cancelled";
                staged.document.reset();
                return staged;
            }
            report.diagnostics.info(wem::DiagCode::AnimStageBaked, "physics baked in " + std::to_string(count) + " clip(s)");
        } else {
            report.diagnostics.info(wem::DiagCode::AnimStageNotBaked,
                                    "physics not baked in " + std::to_string(unbaked.size()) +
                                        " clip(s): the export's Bake physics is off");
        }
    }
    progress.Begin(io::ExportStage::Preparing);
    wem::BakeStages(document, wem::ProfileId::Generic, &bakeHooks, report.diagnostics);
    // These formats write every node, so an IK goal or pole, which no file
    // holds, leaves here once the stages that read it are keys
    // (EDIT_MODE_ANIMATION_NEXT_PLAN.md K2).
    wem::DropAuthoringNodes(document);
    // No reader runs cloth: a cloth baked in full detail goes as bones made from
    // its drivers, and the cage is not drawn (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md
    // §10.6).
    if (wem::CarriesCloth(document)) {
        wem::ExpandClothToBones(document, wem::ProfileId::Generic, report.diagnostics, {options.clothDetail});
        wem::DropClothForProfile(document, wem::ProfileId::Generic, report.diagnostics);
    }
    // A soft body's lumps go as joints, a baked clip's lump tracks as their
    // keys (EDIT_MODE_SOFTBODY_DESIGN.md §12).
    if (wem::CarriesSoft(document)) {
        wem::ExpandSoftToBones(document, wem::ProfileId::Generic, report.diagnostics);
        wem::DropSoftForProfile(document, wem::ProfileId::Generic, report.diagnostics);
    }
    wem::ResampleForTarget(document, wem::ProfileId::Generic, wem::GameOf(document.defaultProfile),
                           report.diagnostics);
    // No reader runs a loop beside a clip: what one holds still is the bone's
    // rest (a sheathed staff lies across the back by such a loop).
    wem::RestStillLoops(document);

    const f32 factor = wem::RescaleFactorBetween(authored, wem::ProfileId::Generic) /
                       static_cast<f32>(wem::CentimetresPer(options.units));
    if (factor != 1.0f) {
        wem::RescaleResult rescaled = wem::RescaleDocument(document, factor);
        report.diagnostics.append(rescaled.diagnostics);
        if (rescaled.ok)
            report.scale = factor;
    }
    // The names the export's dialog gave; none of the passes above renames.
    io::ApplyExportClipNames(document);
    return staged;
}

EncodedTexture EncodeInterchangeImage(const StagedInterchange& staged,
                                      io::IContentProvider* provider,
                                      const wem::InterchangeImage& image) {
    const wem::Document& document = *staged.document;
    if (image.texture >= document.textures.size())
        return {{}, "names no texture the document holds"};
    std::optional<tx::Texture> texture;
    NormalPacking packing = NormalPacking::None;
    if (const auto found = staged.baked.baked.find(image.texture);
        found != staged.baked.baked.end()) {
        // A bake's maps are in the interchange layout already, normals included.
        texture = found->second.texture;
    } else if (provider != nullptr) {
        const std::optional<TextureFile> file =
            ReadTextureFile(*provider, ContentRefOf(document.textures[image.texture]));
        if (!file)
            return {{}, "not readable"};
        TextureDecode decoded = DecodeTexture(file->bytes, file->extension);
        if (!decoded.texture)
            return {{}, decoded.problem};
        texture = std::move(decoded.texture);
        if (image.normalMap && !image.otherUse)
            packing = staged.authoredSc2 ? NormalPacking::XInAlpha : NormalPacking::Auto;
    } else {
        return {{}, "no provider"};
    }
    if (image.channel != wem::ImageChannel::All) {
        KeepChannel(*texture, image.channel);
        packing = NormalPacking::None;
    }
    return EncodePng(std::move(*texture), packing);
}

void WriteInterchangeImages(const StagedInterchange& staged, io::IContentProvider* provider,
                            std::span<const wem::InterchangeImage> images,
                            const std::filesystem::path& folder, TextureExportCounters& counters,
                            wem::Diagnostics& diagnostics, const io::ExportProgress* progress) {
    const io::ExportProgress& said = io::ProgressOr(progress);
    said.Begin(io::ExportStage::WritingTextures, static_cast<u32>(images.size()));
    u32 step = 0;
    for (const wem::InterchangeImage& image : images) {
        said.Step(step++);
        const EncodedTexture png = EncodeInterchangeImage(staged, provider, image);
        if (!png) {
            const std::string what = image.texture < staged.document->textures.size()
                                         ? wem::Describe(staged.document->textures[image.texture])
                                         : image.name;
            diagnostics.warn(wem::DiagCode::TextureUnresolved,
                             "texture '" + what + "' was not written as " + image.name + ": " +
                                 png.problem);
            ++counters.failed;
            continue;
        }
        const std::filesystem::path out = folder / io::FsPathFromUtf8(image.name);
        if (!WriteFileCreatingDirs(out, png.bytes)) {
            diagnostics.warn(wem::DiagCode::Unspecified,
                             "could not write '" + io::PathToUtf8(out) + "'");
            ++counters.failed;
            continue;
        }
        ++counters.exported;
    }
}

bool WriteComposedBeside(wem::Document& document, const std::map<u32, tx::Texture>& media,
                         const std::filesystem::path& file, std::string& error) {
    const std::string folder = io::PathToUtf8(file.stem()) + "_textures/";
    for (const auto& [texture, pixels] : media) {
        if (texture >= document.textures.size())
            continue;
        wem::TextureRef& ref = document.textures[texture];
        const std::string name = folder + ref.path;
        const std::filesystem::path out = file.parent_path() / io::FsPathFromUtf8(name);
        const EncodedTexture png = EncodePng(pixels, NormalPacking::None);
        if (!png || !WriteFileCreatingDirs(out, png.bytes)) {
            error = "could not write '" + io::PathToUtf8(out) + "'" + (png ? "" : ": " + png.problem);
            return false;
        }
        ref.path = name;
        ref.key = wem::TexturePath{name};
    }
    return true;
}

} // namespace whiteout::flakes

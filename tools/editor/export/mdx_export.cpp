// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "mdx_export.h"
#include "pose_stage_physics.h"

#include "attachment_points.h"
#include "corn_effect_build.h"
#include "d3_corn_build.h"
#include "d3_surface_bake.h"
#include "effect_card_bake.h"
#include "export_text.h"
#include "export_texture_set.h"
#include "ground_decal.h"
#include "linear_light.h"
#include "lod_simplify.h"
#include "multitex_particle_bake.h"
#include "pbr_encode.h"
#include "premultiplied_bake.h"
#include "refraction_particle_bake.h"
#include "restated_particle_bake.h"
#include "ribbon_bake.h"
#include "sc2_corn_build.h"
#include "sc2_loops.h"
#include "sc2_passes.h"
#include "sc2_pbr_export.h"
#include "texture_bakes.h"
#include "texture_codec.h"
#include "texture_io.h"

#include "io/m3/m3_model_adapter.h"
#include "io/ow/ow_wem_maps.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_profiles.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"
#if WDX_ENABLE_M2
#include "io/m2/m2_model_adapter.h"
#endif
#if WDX_ENABLE_D2R
#include "io/d2r/d2r_paths.h"
#endif
#if WDX_ENABLE_D4
#include "io/d4/d4_paths.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_texture.h"
#endif

#include <whiteout/models/mdx/writer.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <optional>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace fs = std::filesystem;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

/// How a StarCraft II normal map is restated for Reforged.
///
/// The packing is settled — x rides alpha on the way in and red on the way out
/// — and these two are not: they are conventions of the *art*, not of either
/// container, and they are named here rather than spelled at the call site
/// because they are the one thing in this file a future measurement could
/// overturn.
///
/// Overturned once already: the original swap+invert pair rotated every
/// tangent-space normal 90°. The reaper sweep scored identity best (5.92
/// against 6.07 for the rotation, with a FLAT map at 6.02 between them), and
/// the HD footman shield — the crispest normal-mapped surface in the corpus —
/// agrees on every metric (diff, edge energy, luminance correlation). The two
/// engines share the axis conventions; only the channel PACKING differs.
constexpr tx::pbr::NormalRestatement kNormalRestatement{/*swapXY=*/false, /*invertY=*/false};

/// The folder a converted model's textures land in, named for the game they
/// came out of.
///
/// A Warcraft III mod is one flat namespace rooted at the map or the `.w3mod`,
/// and `Assets/Textures/Marine_Diffuse.dds` dropped straight into it is a name
/// collision waiting for the second game. One folder per source keeps a rip of
/// StarCraft II beside a rip of anything else, and keeps both out of the way of
/// Warcraft III's own `Textures/` — which the stock maps this export names live
/// in and must not be shadowed by.
///
/// Empty for a source with no folder of its own; those textures keep whatever
/// path the model gave them. Diablo IV and Overwatch have no profile, so what
/// their documents name says which it is.
const char* AssetFolderFor(const wem::Document& document) {
    switch (document.assetSource()) {
    case wem::ProfileId::Sc2:
        return "Star2";
    case wem::ProfileId::Heroes:
        return "Heroes";
    case wem::ProfileId::Generic:
#if WDX_ENABLE_OVERWATCH
        if (io::OwHasMarks(document))
            return "Overwatch";
#endif
#if WDX_ENABLE_D4
        if (std::any_of(document.textures.begin(), document.textures.end(),
                        [](const wem::TextureRef& ref) { return io::D4IsCascPath(ref.path); }))
            return "Diablo4";
#endif
        return "";
    default:
        return "";
    }
}

/// Where one texture is written, relative to the model, and what the model then
/// calls it.
///
/// A texture the source named keeps its name and its folders — that is what a
/// Warcraft III path looks like and what a modder expects to find. One the
/// source only had an id for gets `<model>_<index>`, because `#158949.dds` says
/// nothing to anyone and two ids in one folder must not collide. Both go under
/// @p folder when the source has one, and under the user's @p prefix before that.
fs::path OutputRelPath(const std::string& fileName, const std::string& modelStem, std::size_t index,
                       const char* extension, const fs::path& prefix, const char* folder) {
    fs::path relative;
    if (!fileName.empty() && fileName[0] != '#') {
#if WDX_ENABLE_D2R
        // Diablo II Resurrected's storage root is no folder a file can sit in.
        if (io::D2rIsCascPath(fileName)) {
            relative = io::FsPathFromUtf8(io::D2rGamePathKey(fileName));
            relative.replace_extension(extension);
            return prefix / (folder != nullptr && *folder != '\0' ? io::FsPathFromUtf8(folder) / relative : relative);
        }
#endif
        relative = io::FsPathFromUtf8(export_text::ForwardSlashes(fileName));
#if WDX_ENABLE_D4
        // Nor are the folders of Diablo IV's ones to keep: all of its textures are in one.
        if (io::D4IsCascPath(fileName))
            relative = io::FsPathFromUtf8(io::D4NameOfPath(fileName) + extension);
#endif
#if WDX_ENABLE_OVERWATCH
        if (io::OwIsTexturePath(fileName))
            relative = relative.filename();
#endif
        relative.replace_extension(extension);
    } else {
        relative = io::FsPathFromUtf8(modelStem + "_" + std::to_string(index) + extension);
    }
    if (folder != nullptr && *folder != '\0') {
        relative = io::FsPathFromUtf8(folder) / relative;
    }
    return prefix / relative;
}

/// `MdxExportOptions::texturePrefix` as a folder under the model's. A drive or a
/// leading slash is dropped, so the textures never land outside it.
fs::path PrefixFolder(const std::string& prefix) {
    return io::FsPathFromUtf8(export_text::ForwardSlashes(prefix)).relative_path();
}

/// The same path as Warcraft III spells it. MDX texture paths use backslashes,
/// and a forward slash is the one thing the game's own loader will not take.
std::string ToMdxPath(const fs::path& relative) {
    return export_text::BackSlashes(io::PathToUtf8(relative));
}

/// Writes document textures beside the model, converted, each file once: the
/// model's own, and the ones a PopcornFX effect names
/// (M2_CORN_EMITTER_DESIGN.md §10), which are written first, from inside the
/// conversion.
class TextureExporter {
public:
    TextureExporter(const MdxExportRequest& request, const std::vector<wem::TextureRef>& refs,
                    const std::map<u32, BakedTexture>& baked, const char* folder,
                    MdxExportReport& report)
        : request_(request), refs_(refs), baked_(baked), folder_(folder), report_(report),
          extension_(Wc3TextureExtension(request.options.profile)),
          prefix_(PrefixFolder(request.options.texturePrefix)),
          targetDir_(request.subject.outPath.parent_path()),
          stem_(io::PathToUtf8(request.subject.outPath.stem())) {}

    /// Where document texture @p index goes under @p key, relative to the model.
    fs::path RelativePath(u32 index, const std::string& key) const {
        return OutputRelPath(key, stem_, index, ExtensionFor(index, key), prefix_, folder_);
    }

    /// Document texture @p index's key: its path, else its id; empty past the
    /// document's own.
    std::string KeyOf(u32 index) const {
        if (index >= refs_.size())
            return {};
        return refs_[index].path.empty() ? TextureIdKey(refs_[index]) : refs_[index].path;
    }

    /// Writes document texture @p index to @p relative, unless this export
    /// already did; false when it could not be.
    bool Write(u32 index, const std::string& key, const fs::path& relative) {
        const auto [it, fresh] = written_.try_emplace(io::PathToUtf8(relative), false);
        if (fresh)
            it->second = WriteOnce(index, key, relative);
        return it->second;
    }

    /// Write every file-backed texture of @p model that is not the game's own
    /// beside it and repoint the model at what was written.
    ///
    /// `replaceableId != 0` is skipped: those name a runtime team colour, glow
    /// or tileset that no file backs, in either game.
    void ExportModelTextures(::whiteout::mdx::Model& model, const io::ExportProgress& progress) {
        const std::vector<bool> used = MdxTexturesUsed(model);
        // A Diablo II Resurrected packed map keeps a glow mask in its alpha,
        // where Reforged reads where team colour lands: written cleared.
        packedMaps_.assign(model.textures.size(), false);
        for (const ::whiteout::mdx::Material& material : model.materials)
            for (const ::whiteout::mdx::Layer& layer : material.layers)
                for (const ::whiteout::mdx::Layer::SubTexture& sub : layer.subTextures)
                    if (sub.slot == ::whiteout::mdx::Layer::SlotType::ORMMap && sub.textureId < packedMaps_.size())
                        packedMaps_[sub.textureId] = true;
        progress.Begin(io::ExportStage::WritingTextures, static_cast<u32>(model.textures.size()));
        for (std::size_t i = 0; i < model.textures.size(); ++i) {
            progress.Step(static_cast<u32>(i));
            ::whiteout::mdx::Texture& texture = model.textures[i];
            if (texture.replaceableId != 0)
                continue;
            // `toMdx` writes an entry per document texture, read or not. The
            // caller prunes the unread ones, so their files would serve nothing.
            if (!used[i]) {
                ++report_.textures.unused;
                continue;
            }
            // Past the document's own textures are the ones the CONVERSION
            // named: Warcraft III's stock neutral maps, one per HD slot a
            // material had nothing of its own for. Those ship with the game —
            // there is no file here to write, and a prefix in front of
            // `Textures/Black32.dds` would point it at nothing.
            if (i >= refs_.size())
                continue;

            // `toMdx` writes one MDX texture per document texture in order, so
            // the index is the join — the same one `NameIdTextures` makes. The
            // key is the document's: its source's own spelling, which is what
            // the file is read by, where `toMdx` names a stock neutral its HD
            // way; and an id, which the model cannot state.
            std::string key = KeyOf(static_cast<u32>(i));
            if (key.empty())
                key = texture.fileName;
            if (key.empty())
                continue;
            // Warcraft III's own texture is in the game already: it keeps the
            // name the model gives it, with no prefix, and no copy is written
            // to stand in front of it. A bake is a new picture, whatever name
            // its source left it.
            if (!baked_.contains(static_cast<u32>(i)) && InGame(key)) {
                ++report_.textures.inGame;
                continue;
            }

            const fs::path relative = RelativePath(static_cast<u32>(i), key);
            // Named before the write, so a texture that cannot be resolved
            // still leaves the model naming the file a user can drop in by hand.
            texture.fileName = ToMdxPath(relative);
            Write(static_cast<u32>(i), key, relative);
        }
    }

    /// Writes a texture of another model (a trail emitter's), or the @p bake
    /// that stands for it, beside this one, each file once; its path as an
    /// effect names it, or empty.
    std::string WriteForeign(const wem::TextureRef& ref, const BakedTexture* bake) {
        const std::string key = ref.path.empty() ? TextureIdKey(ref) : ref.path;
        if (key.empty())
            return {};
        // An id names no file, so it takes one of its own, which a model texture
        // (`<stem>_<index>`) never does.
        const std::size_t id = key[0] == '#' ? std::strtoul(key.c_str() + 1, nullptr, 10) : 0;
        const fs::path relative = key[0] == '#'
                                      ? OutputRelPath({}, stem_ + "_fdid", id, extension_, prefix_, folder_)
                                      : OutputRelPath(key, stem_, 0, extension_, prefix_, folder_);
        foreignBake_ = bake;
        const bool written = Write(kForeignTexture, key, relative);
        foreignBake_ = nullptr;
        if (!written)
            return {};
        return export_text::ForwardSlashes(io::PathToUtf8(relative));
    }

    /// The index a foreign texture is written under: no bake has it.
    static constexpr u32 kForeignTexture = 0xFFFFFFFFu;

private:
    /// The container document texture @p index is written in. Classic reads a
    /// `.tga` too, so one stays one; a bake has no file to stay like.
    const char* ExtensionFor(u32 index, const std::string& key) const {
        const bool tga = request_.options.profile == wem::ProfileId::Wc3Classic && !baked_.contains(index) &&
                         export_text::Lower(key).ends_with(".tga");
        return tga ? ".tga" : extension_;
    }

    /// Whether @p key names a file Warcraft III ships. An id never does: it is
    /// another game's.
    bool InGame(const std::string& key) const {
        const io::IContentProvider* provider = request_.subject.provider;
        return provider != nullptr && key[0] != '#' && provider->IsGameFile(ProductId::Wc3, key);
    }

    bool WriteOnce(u32 index, const std::string& key, const fs::path& relative) {
        const ExportSubject& subject = request_.subject;
        TextureExportCounters& counters = report_.textures;
        const fs::path outFile = targetDir_ / relative;
        const std::string named = ToMdxPath(relative);

        // A baked map has no file behind it to read — it was made out of two
        // or three of the source's own maps a moment ago — so it short-circuits
        // the resolve and goes straight to the encoder, over any file already
        // there: that file is an earlier export's bake, and keeping it hides
        // every fix to the bake.
        const auto wasBaked = baked_.find(index);
        if (const BakedTexture* bake = index == kForeignTexture   ? foreignBake_
                                       : wasBaked != baked_.end() ? &wasBaked->second
                                                                  : nullptr) {
            // `EncodeBaked` writes a `.dds`; classic reads BLP1.
            const EncodedTexture made = request_.options.profile == wem::ProfileId::Wc3Classic
                                            ? EncodeClassicBlp(*bake)
                                            : EncodeBaked(*bake);
            if (!made.note.empty()) {
                report_.diagnostics.warn(wem::DiagCode::Unspecified,
                                         "the baked texture '" + named + "' " + made.note);
            }
            if (!made) {
                report_.diagnostics.warn(wem::DiagCode::Unspecified, "the baked texture '" + named +
                                                                         "' did not encode: " +
                                                                         made.problem);
                ++counters.failed;
                return false;
            }
            return WriteBytes(outFile, made.bytes);
        }

        std::error_code ec;
        if (fs::exists(outFile, ec)) {
            ++counters.skipped;
            return true;
        }
        if (subject.provider == nullptr) {
            ++counters.failed;
            return false;
        }

        const std::optional<TextureFile> file =
            ReadTextureFile(*subject.provider, ContentRefForKey(key));
        if (!file) {
            report_.diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                     "texture '" + key + "' is not readable");
            ++counters.failed;
            return false;
        }
        const std::string container = io::PathToUtf8(relative.extension());
        // A `.tga` classic keeps is the user's own file, byte for byte.
        if (container == ".tga" && export_text::Lower(file->extension) == container)
            return WriteBytes(outFile, file->bytes);
        TextureDecode decoded = DecodeTexture(file->bytes, file->extension);
#if WDX_ENABLE_D2R
        if (decoded.texture && index < packedMaps_.size() && packedMaps_[index] && io::D2rIsCascPath(key)) {
            decoded.texture->format(::whiteout::textures::PixelFormat::RGBA8);
            const std::span<u8> texels = decoded.texture->mipData(0);
            for (std::size_t t = 3; t < texels.size(); t += 4)
                texels[t] = 0;
        }
#endif
        const EncodedTexture encoded = decoded.texture
                                           ? EncodeWarcraftTextureAs(*decoded.texture, container)
                                           : EncodedTexture{{}, decoded.problem};
        if (!encoded) {
            report_.diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                     "texture '" + key + "' did not convert to " + container +
                                         ": " + encoded.problem);
            ++counters.failed;
            return false;
        }
        return WriteBytes(outFile, encoded.bytes);
    }

    /// Writes one texture's file and counts it.
    bool WriteBytes(const fs::path& outFile, const std::vector<u8>& bytes) {
        if (!WriteFileCreatingDirs(outFile, bytes)) {
            report_.diagnostics.warn(wem::DiagCode::Unspecified,
                                     "could not write '" + io::PathToUtf8(outFile) + "'");
            ++report_.textures.failed;
            return false;
        }
        ++report_.textures.exported;
        return true;
    }

    const MdxExportRequest& request_;
    const std::vector<wem::TextureRef>& refs_;
    const std::map<u32, BakedTexture>& baked_;
    const char* folder_;
    MdxExportReport& report_;
    const char* extension_;
    fs::path prefix_;
    fs::path targetDir_;
    std::string stem_;
    /// Relative path (UTF-8) → whether it was written.
    std::map<std::string, bool> written_;
    /// Per model texture: bound as a packed occlusion/roughness/metalness map.
    std::vector<bool> packedMaps_;
    /// What `WriteForeign` was given of the texture it writes.
    const BakedTexture* foreignBake_ = nullptr;
};

/// A World of Warcraft model an emitter names (GPID / RPID), parsed through
/// @p provider; null when it cannot be read.
std::shared_ptr<renderer::model::IModelSource> LoadWowModel(io::IContentProvider& provider,
                                                            const wem::AssetKey& key) {
#if WDX_ENABLE_M2
    const ContentRef ref =
        key.id != wem::AssetKey::kNoId ? ContentRef::FromFileId(key.id) : ContentRef::FromPath(key.path);
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(ref);
    if (!bytes || bytes->empty())
        return nullptr;
    return io::M2ModelAdapter::Load(ref, std::span<const u8>(bytes->data(), bytes->size()), &provider);
#else
    (void)provider;
    (void)key;
    return nullptr;
#endif
}

/// Whether an export that writes PopcornFX effects makes one of @p emitter.
bool HasM2CornEffect(const wem::M2ParticleEmitterPayload& emitter) {
    return M2CornRefusal(emitter).empty();
}

/// `#<id>` or the path, for a diagnostic and a file name.
std::string KeyName(const wem::AssetKey& key) {
    return key.id != wem::AssetKey::kNoId ? "#" + std::to_string(key.id) : key.path;
}

/// What a World of Warcraft emitter's other models become in its PopcornFX
/// effect (`CornBuildContext::resolveForeign`): its particle model written as an
/// MDX beside this one, whose own particles go to PRE2, and its trail
/// emitters staged as this document is, their textures written beside it.
M2CornForeign ResolveCornForeign(const wem::M2ParticleEmitterPayload& emitter, const MdxExportRequest& request,
                                 TextureExporter& textures) {
    M2CornForeign out;
    io::IContentProvider* provider = request.subject.provider;
    if (provider == nullptr)
        return out;
    const std::string stem = io::PathToUtf8(request.subject.outPath.stem());

    if (!emitter.particleModel.empty()) {
        const std::string key = KeyName(emitter.particleModel);
        const std::shared_ptr<renderer::model::IModelSource> model = LoadWowModel(*provider, emitter.particleModel);
        if (!model) {
            out.notes.push_back("its particle model " + key + " could not be read, so it draws quads");
        } else {
            // Beside the model, as its textures are: Warcraft III resolves an
            // MDX's texture paths from the archive root.
            std::string name;
            for (const char c : key)
                name += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
            MdxExportRequest child;
            child.subject.source = model.get();
            child.subject.provider = provider;
            child.subject.modelName = stem + "_particle" + name;
            child.subject.outPath = request.subject.outPath.parent_path() / io::FsPathFromUtf8(child.subject.modelName + ".mdx");
            child.options = request.options;
            child.options.particles = MdxParticles::Pre2;
            const MdxExportReport made = ExportModelAsMdx(child);
            if (made.ok)
                out.particleModelPath = child.subject.modelName + ".mdx";
            else
                out.notes.push_back("its particle model " + key + " did not export (" + made.error +
                                    "), so it draws quads");
        }
    }

    if (!emitter.trailModel.empty()) {
        const std::string key = KeyName(emitter.trailModel);
        const std::shared_ptr<renderer::model::IModelSource> model = LoadWowModel(*provider, emitter.trailModel);
        io::WemExportResult converted;
        if (model)
            converted = io::ExportModelToWem(*model, provider);
        if (!converted.ok()) {
            out.notes.push_back("its trail model " + key + " could not be read, so it has no trails");
            return out;
        }
        wem::Document& trails = *converted.document;
        wem::RescaleDocument(trails, wem::RescaleFactorBetween(trails.defaultProfile, request.options.profile));
        std::map<u32, BakedTexture> baked;
        if (request.options.textures && request.options.effectCards != EffectCardBake::Off) {
            wem::Diagnostics said;
            RestateParticleLight(trails, provider, &HasM2CornEffect, baked, said);
        }
        for (const wem::Model& model : trails.models) {
            for (const wem::Node& node : model.nodes.nodes) {
                if (node.kind != wem::NodeKind::M2ParticleEmitter || node.removed)
                    continue;
                M2CornForeign::Trail trail;
                trail.emitter = std::get<wem::M2ParticleEmitterPayload>(node.payload);
                if (trail.emitter.texture < trails.textures.size())
                    trail.texturePath = textures.WriteForeign(
                        trails.textures[trail.emitter.texture],
                        baked.contains(trail.emitter.texture) ? &baked.at(trail.emitter.texture)
                                                              : nullptr);
                trail.light = node.native.value(kM2CornLightNative, 0);
                out.trails.push_back(std::move(trail));
            }
        }
    }
    return out;
}

} // namespace

bool NameFaceFxActor(wem::Document& document, std::string_view path, bool add) {
    if (document.models.empty())
        return false;
    wem::NodeTree& tree = document.models.front().nodes;
    for (wem::Node& node : tree.nodes) {
        auto* face = std::get_if<wem::Wc3FaceFxPayload>(&node.payload);
        if (face && node.kind == wem::NodeKind::Wc3FaceFx && !node.removed) {
            face->actor.path = std::string(path);
            return true;
        }
    }
    if (!add)
        return false;
    // A parentless node, as `FAFX` reads into one; the file keeps no place.
    wem::Node node;
    const usize slash = path.find_last_of("/\\");
    const std::string_view leaf = slash == std::string_view::npos ? path : path.substr(slash + 1);
    node.name = std::string(leaf.substr(0, leaf.find('.')));
    node.kind = wem::NodeKind::Wc3FaceFx;
    node.resetPayloadForKind();
    std::get<wem::Wc3FaceFxPayload>(node.payload).actor.path = std::string(path);
    node.poses.push_back(node.local);
    tree.add(std::move(node));
    return true;
}

const char* Wc3TextureExtension(wem::ProfileId profile) {
    if (wem::IsWc3Hd(profile))
        return ".dds";
    if (profile == wem::ProfileId::Wc3Classic)
        return ".blp";
    return "";
}

MdxExportReport ExportModelAsMdx(const MdxExportRequest& request) {
    MdxExportReport report;
    const ExportSubject& subject = request.subject;
    const MdxExportOptions& options = request.options;

    if (subject.source == nullptr && subject.document == nullptr) {
        report.error = "no model on screen";
        return report;
    }
    if (*Wc3TextureExtension(options.profile) == '\0') {
        report.error = std::string(wem::Profile(options.profile).displayName) +
                       " is not a Warcraft III profile";
        return report;
    }

    // Through WEM, always — even for a model that is already Warcraft III. The
    // converters only speak the interchange document, and a `.mdx` round trip
    // through it is the one this build tests every day.
    io::WemExportOptions wemOptions;
    wemOptions.documentName = subject.modelName;
    // A Heroes of the Storm model goes through StarCraft II on the way out.
    // Warcraft III has no shader graph either, so there is nothing to be gained
    // by carrying a MADD into a format that cannot read one — and everything
    // downstream, the surface crossing included, is written against the
    // standard material the retarget produces.
    wemOptions.retargetHeroesToStarCraft2 = true;
    // An item's colour is no map of Diablo II's: it goes as a picture.
    wemOptions.composedMedia = wemOptions.recolouredMediaOnly = options.textures;
    // Warcraft III runs no physics, so what the source simulates goes in as keys.
    wemOptions.bakePhysics = true;
    std::map<u32, ::whiteout::textures::Texture> media;
    // The editor's recordings follow their clips past the ones left out.
    std::vector<std::shared_ptr<const wem::BakeRun>> bakeRuns = options.bakeRuns;
    std::optional<wem::Document> exported = ConvertThroughWem(subject, wemOptions, report, options.clips, &bakeRuns, &media);
    if (!exported)
        return report;
    wem::Document& document = *exported;
    StateSc2Loops(document, report.diagnostics);
    // Before a texture is baked for one. A recording names its nodes by their
    // place, so with any the conversion drops them, once it has played them.
    if (bakeRuns.empty())
        io::DropHiddenEmitters(document, report.diagnostics);
    if (!options.faceActor.empty())
        NameFaceFxActor(document, options.faceActor);
    const io::ExportProgress& progress = io::ProgressOr(subject.progress);
    const auto cancelled = [&] {
        if (!progress.Cancelled())
            return false;
        report.error = "the export was cancelled";
        return true;
    };

    // World of Warcraft's masked env fold, its environment-mapped adds and its
    // two-sampler effect cards have no MDX pass spelling: each becomes a
    // texture of its own, on the source set, before the derive copies the
    // rewritten chains. A three-texture particle has no PRE2 spelling either,
    // and becomes a sheet of its own the same way.
    // World of Warcraft particles become PopcornFX effects only in a Reforged
    // file; the multi-texture bake makes variant sheets for those alone.
    bool corn = false;
    const auto wowEmitters = [&] {
        for (const wem::Model& model : document.models)
            for (const wem::Node& node : model.nodes.nodes)
                if (node.kind == wem::NodeKind::M2ParticleEmitter && !node.removed)
                    return true;
        return false;
    };
    // A Diablo III model's effects are found in the staged document, from its
    // attach points and clip events (D3_CORN_EXPORT_DESIGN.md §3); a StarCraft
    // II model's particle systems are its nodes (SC2_CORN_EXPORT_DESIGN.md §2).
    const bool diablo = wem::GameOf(document.defaultProfile) == wem::Game::Diablo;
    // The PopcornFX a Warcraft III set added in the editor holds is what this
    // export builds, so it builds its own beside the file it writes, as it
    // re-bakes that set's maps.
    SetAsideSc2CornTwins(document);
    const bool starcraft = CarriesSc2Emitters(document);
    if (options.particles == MdxParticles::PopcornFx && wem::IsWc3Hd(options.profile) &&
        (wowEmitters() || diablo || starcraft)) {
        corn = true;
    } else if (options.particles == MdxParticles::PopcornFx && starcraft) {
        report.diagnostics.warn(wem::DiagCode::LossyKindConversion,
                                "Classic has no PopcornFX; every StarCraft II particle system and ribbon stays a "
                                "helper");
    }
    // Nor for a distortion that nothing here will draw.
    if (!corn && bakeRuns.empty())
        io::DropDistortionEmitters(document, report.diagnostics);
    SettleD3Looks(document);
    RestatePointsForWc3(document, report.diagnostics);
    RestateGroundDecals(document, options.profile, report.diagnostics);
    std::map<u32, BakedTexture> wowBakes;
    SlotPasses blended;
    TakeComposed(std::move(media), wowBakes);
    if (options.textures) {
        progress.Begin(io::ExportStage::BakingTextures);
        BakeMaskedFolds(document, subject.provider, wowBakes, report.diagnostics);
        BakeEnvAdds(document, subject.provider, wowBakes, report.diagnostics);
        BakeEffectCards(document, subject.provider, options, wowBakes, blended, report.diagnostics);
        BakeMultiTexParticles(document, subject.provider, options, wowBakes, report.diagnostics, corn);
        if (corn)
            BakeDistortionParticles(document, subject.provider, options, wowBakes, report.diagnostics);
        // PopcornFX has the blend, and an effect's particles keep it.
        BakePremultiplied(document, subject.provider, options, !corn, wowBakes, report.diagnostics);
        BakeWowRibbons(document, subject.provider, options, wowBakes, report.diagnostics);
        if (wem::IsWc3Hd(options.profile) && options.effectCards != EffectCardBake::Off)
            RestateAddedLight(document, subject.provider, blended, wowBakes, report.diagnostics);
        // The dyes before the glow, which multiplies what they coloured.
        BakeD3Dyes(document, subject.provider, wowBakes, report.diagnostics);
        BakeD3Glow(document, subject.provider, wowBakes, report.diagnostics);
        // A PBR source's surfaces as this profile lights them.
        if (EncodesPbrSurfaces(document, options.profile))
            EncodePbrSurfaces(document, subject.provider, options.profile, {.maxTextureSize = options.maxTextureSize},
                              wowBakes, report.diagnostics);
        else
            BakeOverwatchMaps(document, subject.provider, wowBakes, {.forWc3 = wem::IsWc3Hd(options.profile)},
                              report.diagnostics);
        if (options.childFacesCamera)
            BakeD3FacingRim(document, subject.provider, wowBakes, report.diagnostics);
        if (corn) {
            BakeAlphaKeyParticles(document, subject.provider, wowBakes, report.diagnostics);
            BakeRestatedParticles(document, subject.provider, wowBakes, report.diagnostics);
        }
        if (wem::IsWc3Hd(options.profile) && options.effectCards != EffectCardBake::Off)
            RestateParticleLight(document, subject.provider, corn ? &HasM2CornEffect : nullptr,
                                 wowBakes, report.diagnostics);
    }

    CrossEdgeFades(document, subject.provider, wowBakes, wem::IsWc3Hd(options.profile),
                   report.diagnostics);

    // A classic stack has no masked environment, so Diablo III's sheen folds
    // into the glow -- or, with no textures to fold it into, goes.
    if (options.profile == wem::ProfileId::Wc3Classic)
        BakeD3StaticSheen(document, options.textures ? subject.provider : nullptr, wowBakes,
                          report.diagnostics);

    // StarCraft II states a surface as specular + gloss and Reforged as
    // roughness + metalness, and no slot reference crosses that: the ORM has to
    // be *made*. Done before the conversion, on the document, so the derived
    // material has its slot filled by the time `toMdx` reads it and the baked
    // map is a document texture like any other. A model that is not StarCraft
    // II leaves this untouched.
    // A document authored as Warcraft III writes the sets it carries: its
    // StarCraft one was made from them, not the other way.
    const bool fromStarCraft = !wem::IsWc3(document.assetSource());
    // Before any derive, which carries what these add to Warcraft III's set.
    Sc2SlotPasses passes;
    if (fromStarCraft) {
        PlaceSc2Flipbooks(document, report.diagnostics);
        passes = PlanSc2CompositePasses(document, options.profile, report.diagnostics);
        if (wem::IsWc3Hd(options.profile) && options.textures) {
            PlaceSc2Projections(document, passes, report.diagnostics);
            SplitSc2Layers(document, passes, report.diagnostics);
            BandSc2Masks(document, passes, subject.provider, report.diagnostics);
        }
    }
    // The smooth flipbooks' too, on slots a composite is never on.
    passes.merge(blended);
    Sc2PbrBakeResult pbr;
    if (wem::IsWc3Hd(options.profile) && fromStarCraft) {
        if (options.textures) {
            pbr = BakeSc2AsReforgedPbr(document, subject.provider, kNormalRestatement,
                                       report.diagnostics, {.fadesCross = true, .matchLook = true});
            BakeD3AsReforgedPbr(document, subject.provider, pbr.baked, report.diagnostics);
        } else if (document.carries(wem::ProfileId::Sc2) ||
                   document.carries(wem::ProfileId::Heroes)) {
            // The whole StarCraft II surface crossing is baked pixels — the ORM
            // that carries the roughness, the metalness and the team mask, and
            // the base colour that mask needs lightened. With the textures
            // turned off there is nowhere to put any of it, so the model goes
            // out with a Reforged material and no maps: grey, unlit-looking and
            // with no team colour at all. Worth saying, because from the
            // outside that reads as a broken converter.
            report.diagnostics.warn(
                wem::DiagCode::LossyKindConversion,
                "the StarCraft II surface conversion needs to write textures; with them turned "
                "off the model keeps no roughness, metalness or team colour");
        }
    }

    if (fromStarCraft) {
        // On the set the bake filled, whose gains and levels the fades are
        // against; with none, on the source's, which the derive copies.
        const bool baked = wem::IsWc3Hd(options.profile) && options.textures &&
                           document.carries(wem::ProfileId::Wc3Reforged);
        CrossSc2LayerFades(document, report.diagnostics,
                           baked ? wem::ProfileId::Wc3Reforged : wem::ProfileId::Count, pbr.glows,
                           pbr.rims);
        LeaveOutSc2Effects(document, report.diagnostics);
    }

    // Both key by document index, and a bake only ever appends one.
    pbr.baked.merge(wowBakes);
    if (cancelled())
        return report;

    io::MdxExportOptions mdxOptions;
    mdxOptions.profile = options.profile;
    mdxOptions.skinProfile = options.skinProfile;
    mdxOptions.reduceKeys = ExportKeyReduction(options.reduceKeysPercent);
    mdxOptions.clothDetail = options.clothDetail;
    mdxOptions.reduceBones = options.reduceBones;
    mdxOptions.faceBones = options.faceBones;
    mdxOptions.slotPasses = std::move(passes);
    // The ladder (EDIT_MODE_MODELLING_DESIGN.md §8.3): the dialog's setting,
    // else the flag over the model's own, else the model's own.
    mdxOptions.simplifyLod = MakeLodSimplifier();
    if (options.lods) {
        mdxOptions.lodExport = options.lods;
    } else if (options.generateLods && !document.models.empty()) {
        wem::LodExport lods = document.models.front().lodExport;
        lods.generate = *options.generateLods;
        mdxOptions.lodExport = lods;
    }
    // A World of Warcraft multi-texture particle the bake left (it was off, or
    // a map did not decode) keeps one texture in PRE2, and the other two fold
    // in as their mean; each map is read once.
    std::map<std::string, std::optional<Vector4f>> means;
    if (subject.provider != nullptr) {
        mdxOptions.textureMean = [&](const wem::TextureRef& ref) -> std::optional<Vector4f> {
            const std::string key = ref.path.empty() ? TextureIdKey(ref) : ref.path;
            if (key.empty())
                return std::nullopt;
            const auto [it, fresh] = means.try_emplace(key);
            if (fresh)
                it->second = MeanRgba(*subject.provider, ref);
            return it->second;
        };
    }

    TextureExporter textures(request, document.textures, pbr.baked,
                             AssetFolderFor(document), report);
    // The actors a Diablo III model's effects spawn, and the models a StarCraft
    // II emitter's particles are, written after it.
    constexpr u32 kMaxChildActorDepth = 2;
    std::vector<D3ChildActor> childActors;
    std::vector<Sc2ChildModel> childModels;
    // World of Warcraft emitters as PopcornFX effects (M2_CORN_EMITTER_DESIGN.md
    // §2), built beside the model; the conversion calls this only for a
    // Reforged file that has some.
    if (options.particles == MdxParticles::PopcornFx) {
        mdxOptions.crossParticles = [&](wem::Document& staged, wem::Diagnostics& diagnostics) {
            CornBuildContext context;
            context.outputDir = subject.outPath.parent_path();
            context.modelStem = io::PathToUtf8(subject.outPath.stem());
            context.keepSources = options.keepEffectSources;
            context.oneEffectFile = options.oneEffectFile;
            // A `.pkb` names its textures with forward slashes (§15 P0.10).
            context.writer.texturePath = [&](u32 texture) {
                return export_text::ForwardSlashes(
                    io::PathToUtf8(textures.RelativePath(texture, textures.KeyOf(texture))));
            };
            if (options.textures) {
                context.writeTexture = [&](u32 texture) {
                    const std::string key = textures.KeyOf(texture);
                    return !key.empty() && textures.Write(texture, key, textures.RelativePath(texture, key));
                };
                context.resolveForeign = [&](const wem::M2ParticleEmitterPayload& emitter) {
                    return ResolveCornForeign(emitter, request, textures);
                };
            }
            CrossM2EmittersToCorn(staged, context, diagnostics);
            if (diablo && subject.provider != nullptr) {
                // The look the export draws: look-linked effect groups choose by it.
                std::string look;
                if (!document.models.empty()) {
                    const wem::ProfileMaterialSet* set = document.models.front().setFor(wem::ProfileId::Diablo3);
                    if (set != nullptr && set->defaultLook < set->looks.size())
                        look = set->looks.looks[set->defaultLook].name;
                }
                CrossD3EffectsToCorn(staged, context, *subject.provider,
                                     wem::RescaleFactorBetween(document.defaultProfile, options.profile), look,
                                     options.childActorDepth < kMaxChildActorDepth ? &childActors : nullptr,
                                     diagnostics);
            }
            if (starcraft)
                CrossSc2EmittersToCorn(staged, document, context, subject.provider, diagnostics,
                                       options.childActorDepth < kMaxChildActorDepth ? &childModels : nullptr);
        };
    }

    // A ragdoll stage bakes through the host's physics, run afresh for the
    // export rather than from wherever the preview left it.
    StagePhysics bakePhysics;
    const wem::StageHooks bakeHooks = bakePhysics.Hooks();
    mdxOptions.stageHooks = &bakeHooks;
    // The clips' physics bake, a host of its own on each thread
    // (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §8.6).
    mdxOptions.bakePhysics = options.bakePhysics;
    mdxOptions.bakeHooksFor = &StagePhysics::OwnBakeHooks;
    mdxOptions.bakeRuns = std::move(bakeRuns);
    mdxOptions.progress = subject.progress;
    io::MdxExportResult converted = io::ConvertWemToMdx(document, mdxOptions);
    report.diagnostics.append(converted.diagnostics);
    if (!converted.ok()) {
        report.error = converted.error;
        return report;
    }
    if (cancelled())
        return report;
    report.scale = converted.scale;
    report.lods = converted.lods.line;
    if (converted.keys)
        report.keys = io::DescribeKeyReduction(*converted.keys);

    ::whiteout::mdx::Model& model = *converted.model;
    if (options.textures)
        textures.ExportModelTextures(model, progress);
    if (cancelled())
        return report;
    progress.Begin(io::ExportStage::Writing);
    // After the writes, which join `model.textures` to the document by index.
    // A table entry nothing reads is the same garbage whether or not its file
    // was written: StarCraft II's specular went into the baked ORM, and a
    // material that dropped a slot dropped its texture with it.
    PruneMdxTextures(model, MdxTexturesUsed(model));
    // The textures the export did not write as well: the game's own, and every
    // one when it writes none.
    SpellClassicPaths(model);

    // The folder, before the file. `ExportModelTextures` makes one per texture it
    // writes, which is why an export with textures beside it always worked and
    // one with none silently did not: `Writer::write` opens an `ofstream` and a
    // failed open is not an exception, so the export reported success and left
    // no file. Seven of forty Heroes effect models landed exactly there.
    report.error = WriteModelFile(subject.outPath, [&](const std::string& path) {
        ::whiteout::mdx::Writer writer;
        writer.write(path, model,
                     options.hiveMdl ? ::whiteout::mdx::MdlFormat::Hiveworkshop
                                     : ::whiteout::mdx::MdlFormat::WarcraftIII);
        // The conversion left the model loadable and said what that took. The
        // writer checks again, so this is only what a step after it broke.
        for (const ::whiteout::mdx::LoadFinding& finding : writer.lastReport().findings)
            if (finding.repaired)
                report.diagnostics.warn(wem::DiagCode::Unspecified, ::whiteout::mdx::describe(finding),
                                        wem::ElementRef(wem::ElementKind::Document, 0));
    });
    if (!report.error.empty())
        return report;

    // What its effects draw a model of, beside it, an export of its own one
    // level deeper.
    const auto writeChild = [&](renderer::model::IModelSource& source, const std::string& file, bool facesCamera,
                                const std::string& what) {
        MdxExportRequest childRequest;
        childRequest.subject.source = &source;
        childRequest.subject.provider = subject.provider;
        childRequest.subject.m3Profile = subject.m3Profile;
        childRequest.subject.outPath = subject.outPath.parent_path() / io::FsPathFromUtf8(file);
        childRequest.subject.modelName = io::PathToUtf8(io::FsPathFromUtf8(file).stem());
        childRequest.subject.onHost = subject.onHost;
        childRequest.options = options;
        childRequest.options.childActorDepth = options.childActorDepth + 1;
        childRequest.options.childFacesCamera = facesCamera;
        childRequest.options.clips.clear();
        childRequest.options.bakeRuns.clear();
        childRequest.options.lods.reset();
        const MdxExportReport written = ExportModelAsMdx(childRequest);
        if (written.ok)
            report.diagnostics.info(wem::DiagCode::LossyKindConversion, what + " is written as '" + file + "'");
        else
            report.diagnostics.warn(wem::DiagCode::LossyKindConversion, what + " was not written: " + written.error);
    };
    // Each actor a Diablo III effect spawns; its attachment names it
    // (D3_CORN_EXPORT_DESIGN.md §13).
    if (!childActors.empty() && subject.provider != nullptr) {
        ForEachD3ChildActor(
            *subject.provider, childActors,
            [&](const D3ChildActor& child, renderer::model::IModelSource& source) {
                writeChild(source, child.file, child.facesCamera, "the actor '" + child.name + "' its effects spawn");
            },
            report.diagnostics);
    }
    // Each model a StarCraft II emitter's particles are; the `.pkb` names it
    // (SC2_CORN_EXPORT_DESIGN.md §5.5).
    for (const Sc2ChildModel& child : childModels) {
        const std::string what = "the particle model '" + child.path + "'";
        if (const auto source = io::M3ModelAdapter::Load(ContentRef::FromPath(child.path), child.bytes))
            writeChild(*source, child.file, false, what);
        else
            report.diagnostics.warn(wem::DiagCode::LossyKindConversion, what + " was not written: nothing in it draws");
    }

    report.ok = true;
    return report;
}

} // namespace whiteout::flakes

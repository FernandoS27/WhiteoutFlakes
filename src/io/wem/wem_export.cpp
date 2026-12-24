#include "io/wem/wem_export.h"

#include "io/wem/wem_import.h"
#include "io/wem/wem_profiles.h"

#include "io/mdx_model_adapter.h"
#include "whiteout/flakes/util/path_utf8.h"

#if WDX_ENABLE_M2
#include "io/m2/m2_model_adapter.h"
#include "io/wow/wmo_model_adapter.h"
#include <whiteout/models/m2/sequence_loader.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/wmo_converter.h>
#include <whiteout/textures/blp/blp.h>
#endif
#if WDX_ENABLE_M3
#include "io/m3/m3_model_adapter.h"
#include <whiteout/models/m3/engine_compat.h>
#endif
#if WDX_ENABLE_D2R
#include "io/d2r/d2r_model_adapter.h"
#include "io/d2r/d2r_wem_export.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_model_adapter.h"
#include "io/ow/ow_wem_export.h"
#endif
#if WDX_ENABLE_D4
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_wem_export.h"
#endif
#if WDX_ENABLE_D3
#include <whiteout/models/wem/d3_converter.h>
#include "io/d3/d3_asset_provider.h"
#include "io/d3/d3_model_adapter.h"
#endif

#include <whiteout/models/cross/m2_wc3_attachments.h>
#include <whiteout/models/cross/m2_wc3_emitters.h>
#include <whiteout/models/cross/m2_wc3_lights.h>
#include <whiteout/models/cross/m2_wc3_sequences.h>
#include <whiteout/models/wem/anim/crossing.h>
#include <whiteout/models/wem/anim/curve_bake.h>
#include <whiteout/models/wem/anim/key_reduce.h>
#include <whiteout/models/wem/anim/stage_bake.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/game_minimum.h>
#include <whiteout/models/wem/inline_models.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/models/wem/nodes/remove.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/cloth_bake.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/soft_bake.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/skinning/reduce.h>
#include <whiteout/models/wem/writer.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>

namespace whiteout::flakes::io {

namespace {

/// The `.m2` header version the block records.
///
/// `m2::Model` does not carry one — the parser consumes it and keeps nothing —
/// and neither does the adapter, so the writer states the parser's own default.
/// A caller that knows better cannot say so today; when the adapter starts
/// keeping the version, this is the one line that changes.
constexpr u32 kM2SourceVersion = 274;

#if WDX_ENABLE_M2
/// Write what the *spawn* resolved into the slots the file leaves blank.
///
/// A World of Warcraft creature names none of its own skins: the slot carries a
/// texture *type* (11/12/13 for a creature, 1/6/8 for a character) and the game
/// fills it from the display record at spawn. `fromM2` sees only the parsed
/// model, so those refs come back keyed on nothing and the document draws
/// white — which is exactly what a `.wem` must not do, since its whole premise
/// is that it names its own textures.
///
/// `slotType` keeps the texture type, so a host that wants to restyle the model
/// still knows the slot. `replaceableId` is cleared once the key is concrete:
/// every generic reader (`FlattenSurface`, the glTF exporter) takes a nonzero
/// id for a slot that names no file, and would leave the skin out.
// One track of @p source with @p parent's arrays for @p played appended after
// its @p own. Levelled first by the client's rule that an index past the end
// reads array 0, so the new clips land at their own indices.
template <class T>
void AppendParentClips(::whiteout::m2::AnimationTrack<T>& track,
                       const ::whiteout::m2::AnimationTrack<T>* parent, usize own,
                       std::span<const u32> played) {
    constexpr u16 kNoGlobalLoop = 0xFFFF;
    if (track.globalSequenceId != kNoGlobalLoop)
        return; // a global loop plays over every clip already
    const bool hadKeys = !track.timestamps.empty();
    while (track.timestamps.size() < own) {
        track.timestamps.push_back(hadKeys ? track.timestamps[0] : std::vector<u32>{});
        track.values.push_back(hadKeys ? track.values[0] : std::vector<T>{});
    }
    const bool fromParent = parent && parent->globalSequenceId == kNoGlobalLoop &&
                            !parent->timestamps.empty();
    if (!hadKeys && fromParent)
        track.interpolationType = parent->interpolationType;
    for (const u32 p : played) {
        const usize at = fromParent && p < parent->timestamps.size() ? p : 0;
        track.timestamps.push_back(fromParent ? parent->timestamps[at] : std::vector<u32>{});
        track.values.push_back(fromParent && at < parent->values.size() ? parent->values[at]
                                                                          : std::vector<T>{});
    }
    // Lazy-load bookkeeping has nothing left to find: the keys are all here.
    track.timestampRefs.clear();
    track.valueRefs.clear();
}

/// An SKPD child plays its parent skeleton's clips (M2_FLAGS_RE.md §3.15), and
/// a `.wem` names no parent, so they go in as the child's own, posed as 12.1
/// poses them: the parent's bone of the same index, the child's pivots.
::whiteout::m2::Model M2WithParentClips(const M2ModelAdapter& adapter) {
    ::whiteout::m2::Model model = adapter.SourceModel();
    const std::vector<u32> played = adapter.ParentSequencesPlayed();
    if (played.empty() || !model.parentSkeleton)
        return model;
    for (const u32 p : played) {
        if (::whiteout::m2::parentSequenceKeysPending(model, p))
            ::whiteout::m2::loadParentSequence(model, p);
    }
    const auto& parent = *model.parentSkeleton;
    const usize own = model.sequences.size();
    for (usize i = 0; i < model.bones.size(); ++i) {
        auto& bone = model.bones[i];
        const ::whiteout::m2::Bone* from = i < parent.bones.size() ? &parent.bones[i] : nullptr;
        AppendParentClips(bone.translation, from ? &from->translation : nullptr, own, played);
        AppendParentClips(bone.rotation, from ? &from->rotation : nullptr, own, played);
        AppendParentClips(bone.scale, from ? &from->scale : nullptr, own, played);
    }
    for (const u32 p : played)
        model.sequences.push_back(parent.sequences[p]);
    return model;
}

void BakeM2Replaceables(wem::Document& document, const M2ModelAdapter& adapter,
                        wem::Diagnostics& diagnostics,
                        std::map<u32, ::whiteout::textures::Texture>* media = nullptr) {
    namespace tx = ::whiteout::textures;
    const std::span<const std::string> resolved = adapter.ReplaceableTextures();
    for (usize i = 0; i < document.textures.size(); ++i) {
        wem::TextureRef& ref = document.textures[i];
        if (wem::KeyKind(ref.key) != wem::TextureKeyKind::None || ref.slotType == 0)
            continue;
        const std::string key =
            ref.slotType < resolved.size() ? resolved[ref.slotType] : std::string();
        const auto composed =
            std::find_if(adapter.ComposedTextures().begin(), adapter.ComposedTextures().end(),
                         [&](const M2ComposedTexture& sheet) {
                             return sheet.textureType == ref.slotType && sheet.width != 0 &&
                                    sheet.rgba.size() == static_cast<usize>(sheet.width) * sheet.height * 4;
                         });
        if (key.empty() && media != nullptr && composed != adapter.ComposedTextures().end()) {
            // The sheet the game composed: no file holds it, so it travels as
            // pixels under a name of its own.
            tx::Texture sheet = tx::Texture::create2D(tx::PixelFormat::RGBA8, composed->width, composed->height, 1);
            std::copy(composed->rgba.begin(), composed->rgba.end(), sheet.mipData(0).begin());
            media->insert_or_assign(static_cast<u32>(i), std::move(sheet));
            ref.path = "composed_" + std::to_string(ref.slotType) + ".png";
            ref.replaceableId = 0;
            continue;
        }
        if (key.empty()) {
            // A character body composite lands here: the game builds those
            // pixels at load and no file holds them, so there is no key to
            // write. Saying so beats a silently white model.
            diagnostics.warn(wem::DiagCode::TextureUnresolved,
                             "texture type " + std::to_string(ref.slotType) +
                                 " is filled by the game and nothing resolved it; "
                                 "the slot is written blank",
                             wem::ElementRef(wem::ElementKind::Texture, static_cast<u32>(i)));
            continue;
        }
        // `#<id>` is ContentRef::Describe's spelling of a fileDataID, which is
        // what WowReplaceableTextures hands back for retail content; anything
        // else is a path.
        if (key.size() > 1 && key[0] == '#') {
            ref.key = wem::TextureFileDataId{
                static_cast<u32>(std::strtoul(key.c_str() + 1, nullptr, 10))};
        } else {
            ref.key = wem::TexturePath{key};
            ref.path = key;
        }
        ref.replaceableId = 0;
    }
}

/// Each section of the model whose `skinSectionId` the actor's visible set
/// leaves out is flagged hidden. Nothing for a model with no set.
void HideUndrawnM2Sections(wem::Document& document, const M2ModelAdapter& adapter) {
    const std::vector<u16>* drawn = adapter.VisibleGeosets();
    if (drawn == nullptr || document.models.empty())
        return;
    for (wem::Mesh& mesh : document.models.front().meshes) {
        for (wem::MeshSection& section : mesh.sections) {
            const i64 id = section.native.value("skinSectionId", -1);
            if (id >= 0 && !std::binary_search(drawn->begin(), drawn->end(), static_cast<u16>(id)))
                section.flags |= wem::SectionFlags::Hidden;
        }
    }
}

/// A particle emitter whose colour index is 11..13 takes the creature
/// display's particle colours, resolved at spawn like its skins. The adapter's
/// emitter configs already carry them, in emitter order — the order the
/// import appended the nodes in.
void BakeM2ParticleColors(wem::Document& document, M2ModelAdapter& adapter) {
    if (document.models.empty())
        return;
    const auto configs = adapter.GetM2ParticleConfigs();
    usize emitter = 0;
    for (wem::Node& node : document.models.front().nodes.nodes) {
        auto* payload = std::get_if<wem::M2ParticleEmitterPayload>(&node.payload);
        if (payload == nullptr)
            continue;
        const usize index = emitter++;
        if (index >= configs.size() ||
            renderer::M2ParticleColorOverride::SlotOf(static_cast<i32>(payload->colorIndex)) < 0 ||
            configs[index].colorValues.size() != payload->colors.size())
            continue;
        payload->colors = configs[index].colorValues;
    }
}

/// A WMO's doodads, as the loader placed them: each distinct `.m2` converted
/// the way an exported `.m2` is and appended, and every attachment that places
/// it pointed at it.
void AppendWmoDoodads(wem::Document& document, const WmoModelAdapter& wmo, wem::Diagnostics& diagnostics) {
    if (document.models.empty())
        return;
    std::unordered_map<M2ModelAdapter*, u32> modelOf;
    u32 unresolved = 0;
    // By index: an append grows `models`, and the WMO's nodes move with it.
    const u32 nodes = document.models.front().nodes.size();
    for (u32 n = 0; n < nodes; ++n) {
        const i64 doodad = document.models.front().nodes.nodes[n].native.value("wmoDoodad", -1);
        if (doodad < 0)
            continue;
        M2ModelAdapter* m2 = wmo.DoodadModel(static_cast<u32>(doodad));
        auto it = m2 ? modelOf.find(m2) : modelOf.end();
        if (m2 && it == modelOf.end()) {
            wem::Result<wem::Document> converted =
                wem::M2Converter{}.fromM2(M2WithParentClips(*m2), kM2SourceVersion);
            diagnostics.append(converted.diagnostics);
            u32 at = wem::kInvalidIndex;
            if (converted.ok()) {
                wem::Document child = converted.take();
                BakeM2Replaceables(child, *m2, diagnostics);
                BakeM2ParticleColors(child, *m2);
                at = wem::AppendDocument(document, std::move(child), diagnostics);
            }
            it = modelOf.emplace(m2, at).first;
        }
        if (!m2 || it->second == wem::kInvalidIndex) {
            ++unresolved;
            continue;
        }
        std::get<wem::AttachmentPayload>(document.models.front().nodes.nodes[n].payload).model = it->second;
    }
    if (unresolved != 0) {
        diagnostics.warn(wem::DiagCode::AssetUnresolved,
                         std::to_string(unresolved) +
                             " doodad(s) name a model that is not on screen; their attachments stay empty");
    }
}

/// A texture's mean alpha, shader 23's layer heights, read through what the WMO
/// itself was read through.
std::function<std::optional<f32>(const wem::TextureRef&)> WmoMeanAlpha(IContentProvider* provider) {
    if (provider == nullptr)
        return {};
    return [provider](const wem::TextureRef& ref) -> std::optional<f32> {
        const auto* fileId = std::get_if<wem::TextureFileDataId>(&ref.key);
        const std::optional<std::vector<u8>> bytes =
            provider->ReadFile(fileId ? ContentRef::FromFileId(fileId->value) : ContentRef::FromPath(ref.path));
        if (!bytes)
            return std::nullopt;
        ::whiteout::textures::blp::Parser parser;
        auto texture = parser.parse(*bytes);
        if (!texture || texture->width() == 0 || texture->height() == 0)
            return std::nullopt;
        texture->format(::whiteout::textures::PixelFormat::RGBA8);
        const ::whiteout::textures::MipLevel& top = texture->mipLevel(0);
        const std::span<const u8> rgba = texture->data().subspan(top.offset);
        const std::size_t texels = static_cast<std::size_t>(top.width) * top.height;
        if (rgba.size() < texels * 4)
            return std::nullopt;
        u64 sum = 0;
        for (std::size_t i = 0; i < texels; ++i)
            sum += rgba[i * 4 + 3];
        return static_cast<f32>(static_cast<f64>(sum) / (255.0 * static_cast<f64>(texels)));
    };
}
#endif

#if WDX_ENABLE_M3
/// Bake the `.m3a` files the host attached into the document's clips.
///
/// StarCraft II keeps a good deal of animation outside the model: 447 `.m3a`
/// files ship beside the StarCraft II corpus and 663 beside Heroes', and 429 of
/// the 33,060 StarCraft II models carry no sequence of their own at all — a
/// cinematic actor like `SM_RaynorMarine` moves entirely through attached
/// files. The game pairs them by catalog entry (`CModel.RequiredAnims`); we
/// have no catalog, so the pairing is the host's — the `Anims` button,
/// `--attach-anim`. That makes an attached file as much a part of what is on
/// screen as the Diablo III dressing below, and an export that read only the
/// model would write one that cannot move.
///
/// The join inside is `animId` alone, so this adds motion for channels the
/// document already declares and skips the rest; `mergeAnimation` reports how
/// many of each file's sequences landed.
void BakeM3ExternalAnimations(const M3ModelAdapter& adapter, const wem::M3Converter& converter,
                              wem::Document& document, wem::Diagnostics& diagnostics) {
    const std::span<const M3ModelAdapter::AttachedAnimation> attached =
        adapter.AttachedAnimations();
    if (attached.empty() || document.models.empty())
        return;
    for (usize i = 0; i < attached.size(); ++i) {
        const ::whiteout::m3::Model* animation = adapter.AttachedAnimationModel(i);
        if (animation == nullptr)
            continue;
        // `fromM3` builds a one-model document, so the target is index 0.
        const usize before = document.clips.size();
        wem::Result<u32> merged = converter.mergeAnimation(document, 0, *animation);
        // Which file each merged clip came from, for the Sequences dialog.
        for (usize c = before; c < document.clips.size(); ++c)
            if (document.clips[c].native.value("external", 0) != 0)
                document.clips[c].native.setText("external", attached[i].label);
        diagnostics.append(merged.diagnostics);
        diagnostics.info(wem::DiagCode::Unspecified,
                         "external animation '" + attached[i].label + "': " +
                             std::to_string(merged.value.value_or(0)) + " of " +
                             std::to_string(attached[i].sequenceCount) + " sequence(s) merged");
    }
}
#endif

#if WDX_ENABLE_D3
/// Stamp the host's dressing onto the sections the converter just built.
///
/// Which armour draws is **equipment state**: `ActorModel_ApplyLook` flips
/// visibility on sub-objects that were there all along, and the answer lives on
/// `D3CharacterAppearance` and reaches the adapter as `SetGeosetHidden`. The
/// converter reads the `.app` and sees none of it, so a dressed character would
/// export naked — the same argument the look already makes, one level down.
///
/// The join is the adapter's own emission order: a `D3SubObjectRef` names the
/// geoset and the index within it, which are exactly the mesh and the section
/// the import created.
void BakeD3Dressing(const D3ModelAdapter& adapter, wem::Document& document) {
    const std::span<const u8> hidden = adapter.GeosetHidden();
    const std::span<const u32> looks = adapter.GeosetLooks();
    const std::span<const i32> dyes = adapter.GeosetDyes();
    if (hidden.empty() && looks.empty() && dyes.empty())
        return;

    // The actor's own appearance, not a child model riding a hardpoint.
    const u32 model = wem::D3Converter::FindAppearanceModel(document, adapter.AppearanceSno());
    if (model == wem::kInvalidIndex || model >= document.models.size())
        return;
    wem::Model& target = document.models[model];

    const std::span<const D3SubObjectRef> emitted = adapter.EmittedSubObjects();
    for (usize g = 0; g < emitted.size(); ++g) {
        const usize mesh = emitted[g].geoSet;
        const usize section = emitted[g].index;
        if (mesh >= target.meshes.size() || section >= target.meshes[mesh].sections.size())
            continue;
        wem::MeshSection& out = target.meshes[mesh].sections[section];
        if (g < hidden.size()) {
            // Assigned, never or-ed in: the converter already set the flag from
            // its own default wardrobe, and the host's answer replaces it.
            const u32 flags = static_cast<u32>(out.flags);
            const u32 bit = static_cast<u32>(wem::SectionFlags::Hidden);
            out.flags = static_cast<wem::SectionFlags>(hidden[g] ? (flags | bit) : (flags & ~bit));
        }
        // The two per-piece overrides. Their defaults are "the model's look"
        // and "undyed", so an entry appears only where something overrode.
        if (g < looks.size() && looks[g] != adapter.LookIndex())
            out.native.set("lookOverride", static_cast<i64>(looks[g]));
        if (g < dyes.size() && dyes[g] != 0)
            out.native.set("dye", static_cast<i64>(dyes[g]));
    }
}
#endif

} // namespace

std::string DescribeKeyReduction(const wem::KeyReduceReport& report) {
    char line[160];
    std::snprintf(line, sizeof(line), "%llu -> %llu, largest move %.4g (tolerance %.4g)",
                  static_cast<unsigned long long>(report.keysBefore),
                  static_cast<unsigned long long>(report.keysAfter), static_cast<double>(report.maxError),
                  static_cast<double>(report.tolerance));
    return line;
}

std::string DescribeOptimizeReport(const wem::OptimizeReport& report) {
    std::string line;
    const auto part = [&line](u32 count, const char* what) {
        if (count == 0)
            return;
        line += (line.empty() ? "" : ", ") + std::to_string(count) + " " + what;
    };
    part(report.meshesMerged, "mesh(es) merged into another");
    part(report.meshesRemoved, "empty mesh(es) dropped");
    part(report.nodesRemoved, "node(s) removed");
    part(report.helpersPromoted, "helper(s) made bones to take their weights");
    part(report.slotsMerged, "duplicate material(s) merged");
    part(report.slotsRemoved, "unused material(s) dropped");
    part(report.texturesMerged, "duplicate texture(s) merged");
    part(report.texturesRemoved, "unused texture(s) dropped");
    part(report.keysRemoved, "key(s) no frame can tell apart removed");
    part(report.channelsDropped, "channel(s) nothing keys dropped");
    // A model's FaceFX actor moves bones the file does not key: said, because
    // it is why they are still there, or why no node went at all.
    u32 bound = 0;
    u32 unread = 0;
    for (const wem::ModelOptimizeReport& model : report.models) {
        bound += model.boundNodes;
        unread += model.nodesKeptForActor ? 1u : 0u;
    }
    part(bound, "bone(s) kept for the FaceFX actor that moves them");
    if (unread != 0)
        line += (line.empty() ? "" : ", ") +
                std::string("every node kept: the model's FaceFX actor could not be read");
    return line;
}

bool CanExportModelToWem(const renderer::model::IModelSource& source) {
    if (dynamic_cast<const MdxModelAdapter*>(&source))
        return true;
#if WDX_ENABLE_M2
    if (dynamic_cast<const M2ModelAdapter*>(&source) || dynamic_cast<const WmoModelAdapter*>(&source))
        return true;
#endif
#if WDX_ENABLE_M3
    if (dynamic_cast<const M3ModelAdapter*>(&source))
        return true;
#endif
#if WDX_ENABLE_D3
    if (dynamic_cast<const D3ModelAdapter*>(&source))
        return true;
#endif
#if WDX_ENABLE_D2R
    if (dynamic_cast<const D2rModelAdapter*>(&source))
        return true;
#endif
#if WDX_ENABLE_OVERWATCH
    if (dynamic_cast<const OwModelAdapter*>(&source))
        return true;
#endif
#if WDX_ENABLE_D4
    // A `.prt` opened alone draws only its particles, which do not export.
    if (const auto* d4 = dynamic_cast<const D4ModelAdapter*>(&source))
        return !d4->PlaysParticlesAlone();
#endif
    return false;
}

WemExportResult ExportModelToWem(renderer::model::IModelSource& source, IContentProvider* provider,
                                 const WemExportOptions& options) {
    WemExportResult result;

    // After every bake: the dressing, the replaceable skins and the attached
    // animations are part of what draws, so they are what the pass keeps.
    const auto finish = [&options](WemExportResult& out) {
        if (out.document && !options.documentName.empty())
            out.document->name = options.documentName;
        if (out.document && options.optimize) {
            out.optimized = wem::OptimizeDocument(*out.document, *options.optimize);
            for (const wem::Diagnostic& entry : out.optimized->diagnostics.all())
                if (entry.severity == wem::Severity::Error)
                    out.diagnostics.add(entry.severity, entry.code, entry.message, entry.where, entry.profile);
        }
    };

    if (auto* mdx = dynamic_cast<MdxModelAdapter*>(&source)) {
        result.formatId = "mdx";
        wem::MdxConverter converter;
        // One import, up to two material sets: the classic/Reforged split is
        // per LAYER on disk (§7.2.1), so a file carrying both produces both and
        // a classic-only file produces no Reforged set at all.
        wem::Result<wem::Document> converted = converter.fromMdx(mdx->SourceModel());
        result.diagnostics = std::move(converted.diagnostics);
        if (!converted.ok()) {
            result.error = "the Warcraft III model did not convert";
            return result;
        }
        result.document = converted.take();
        if (options.artTier)
            NameWc3ArtTier(*result.document, *options.artTier);
        finish(result);
        return result;
    }

#if WDX_ENABLE_M2
    if (auto* m2 = dynamic_cast<M2ModelAdapter*>(&source)) {
        result.formatId = "m2";
        wem::M2Converter converter;
        wem::Result<wem::Document> converted =
            converter.fromM2(M2WithParentClips(*m2), kM2SourceVersion);
        result.diagnostics = std::move(converted.diagnostics);
        if (!converted.ok()) {
            result.error = "the World of Warcraft model did not convert";
            return result;
        }
        result.document = converted.take();
        BakeM2Replaceables(*result.document, *m2, result.diagnostics,
                           options.composedMedia ? &result.media : nullptr);
        BakeM2ParticleColors(*result.document, *m2);
        if (options.drawnSectionsOnly)
            HideUndrawnM2Sections(*result.document, *m2);
        finish(result);
        return result;
    }

    if (auto* wmo = dynamic_cast<WmoModelAdapter*>(&source)) {
        result.formatId = "wmo";
        wem::WmoImportOptions wmoOptions;
        wmoOptions.doodadSets.assign(wmo->DoodadSets().begin(), wmo->DoodadSets().end());
        wmoOptions.meanAlpha = WmoMeanAlpha(wmo->Provider());
        wem::Result<wem::Document> converted = wem::WmoConverter{}.fromWmo(wmo->SourceModel(), wmoOptions);
        result.diagnostics = std::move(converted.diagnostics);
        if (!converted.ok()) {
            result.error = "the World of Warcraft map object did not convert";
            return result;
        }
        result.document = converted.take();
        AppendWmoDoodads(*result.document, *wmo, result.diagnostics);
        finish(result);
        return result;
    }
#endif

#if WDX_ENABLE_M3
    if (auto* m3 = dynamic_cast<M3ModelAdapter*>(&source)) {
        result.formatId = "m3";
        wem::M3Converter converter;

        // The profile is the storage's game where the caller names it, and
        // otherwise follows the MODL version — v30+ is Heroes — which the
        // adapter has not touched, so the converter's own rule stands. It is
        // read here rather than left to `fromM3` because the retarget below
        // lowers the version to v29 and the answer would change: a Heroes model
        // written out for StarCraft II is still Heroes *content*, and its
        // textures belong under `Heroes\`.
        // As the file holds it: the adapter draws a Heroes MADD through a
        // restored standard, which is not the material the file has.
        const whiteout::m3::Model authored = m3->AuthoredModel();
        const wem::ProfileId profile =
            options.m3Profile ? *options.m3Profile
                              : wem::M3Converter::ProfileForVersion(
                                    authored.getVersion() < 0 ? 30u : static_cast<u32>(authored.getVersion()));

        // Heroes of the Storm's half of MD34, rewritten as StarCraft II's.
        // Everything downstream of here — the derive, the surface crossing in
        // `sc2_pbr_export.cpp`, `exportPbr` — is written against a
        // `StandardMaterial`, and a shader-graph material is not one. Reversing
        // it at the model level does the job once, in the one place that knows
        // how, and reports per material what the reversal could not carry.
        whiteout::m3::EngineConversion retargeted;
        const whiteout::m3::Model* model = &authored;
        if (options.retargetHeroesToStarCraft2 && whiteout::m3::isHeroesOnly(authored)) {
            retargeted = whiteout::m3::toStarCraft2(authored);
            if (retargeted.converted) {
                model = &retargeted.model;
                for (const std::string& loss : retargeted.lossy) {
                    result.diagnostics.info(wem::DiagCode::LossyKindConversion,
                                            "Heroes -> StarCraft II: " + loss);
                }
            } else {
                // Not fatal: the converter reverses a MADD per material and
                // keeps the blob beside whatever it gets, so a model this
                // refuses whole still converts in part. Saying so is the point
                // — the material it names is the one that will come out blank.
                result.diagnostics.warn(wem::DiagCode::LossyKindConversion,
                                        "this Heroes model has no StarCraft II form (" +
                                            retargeted.blocker +
                                            "); converting it as authored instead");
            }
        }

        wem::M3ImportOptions layout;
        layout.foldRecordBones = layout.splitByMaterial = options.m3ForEditing;
        wem::Result<wem::Document> converted = converter.fromM3(*model, profile, layout);
        result.diagnostics.append(converted.diagnostics);
        if (!converted.ok()) {
            result.error = "the StarCraft II model did not convert";
            return result;
        }
        result.document = converted.take();
        // What the host attached is what the model animates by — see
        // BakeM3ExternalAnimations. Nothing in the `.m3` could have named it.
        BakeM3ExternalAnimations(*m3, converter, *result.document, result.diagnostics);
        finish(result);
        return result;
    }
#endif

#if WDX_ENABLE_D3
    if (auto* d3 = dynamic_cast<D3ModelAdapter*>(&source)) {
        result.formatId = "d3";
        wem::D3Converter converter;

        wem::D3ImportOptions d3Options;
        d3Options.importAnimation = options.importAnimation;
        d3Options.materialLook = options.materialLook;
        if (d3Options.materialLook.empty()) {
            // What the user is looking at IS what "export this" means. The
            // adapter's look index is the engine's weighted pick unless the
            // host changed it, and either way it is the one on screen.
            const std::span<const std::string> looks = d3->Looks();
            if (d3->LookIndex() < looks.size())
                d3Options.materialLook = looks[d3->LookIndex()];
        }

        // The materials live on assets the appearance only names — a ShaderMap
        // and two whole Shaders per sub-object — so without a provider the
        // render state is simply missing. That is a degraded export rather than
        // a failed one, which is why the null case still runs.
        std::unique_ptr<D3AssetProvider> assetProvider;
        std::unique_ptr<wem::AssetSource> assets;
        if (provider) {
            assetProvider = std::make_unique<D3AssetProvider>(provider);
            assets = std::make_unique<wem::AssetSource>(*assetProvider);
        }

        // An actor is the unit where there is one (§9.1): it carries the attach
        // points, the anim set and the look, none of which the appearance
        // states. A browsed `.app` has no actor and converts as parts.
        wem::Result<wem::Document> converted =
            (d3->SourceActor() && assets)
                ? converter.fromActor(*d3->SourceActor(), *assets, d3Options)
                : converter.fromAppearance(d3->SourceAppearance(), assets.get(), d3Options);
        result.diagnostics = std::move(converted.diagnostics);
        if (!converted.ok()) {
            result.error = "the Diablo III model did not convert";
            return result;
        }
        result.document = converted.take();
        // **The dressing is what the user is looking at**, and the converter
        // cannot see it: which armour draws is equipment state the host applied
        // with `SetGeosetHidden`, not anything the `.app` says. Without this a
        // dressed Barbarian exports naked — the same argument the look above
        // already makes, one level down.
        BakeD3Dressing(*d3, *result.document);
        finish(result);
        return result;
    }
#endif

#if WDX_ENABLE_D2R
    // From the adapter, which holds what is drawn: the shown variants, the
    // grafted items and the poses (d2r_wem_export.h).
    if (auto* d2r = dynamic_cast<D2rModelAdapter*>(&source)) {
        result.formatId = "d2r";
        wem::Document document;
        if (!ExportD2rToWem(*d2r, document, result.diagnostics)) {
            result.error = "the Diablo II Resurrected model did not convert";
            return result;
        }
        result.document = std::move(document);
        finish(result);
        return result;
    }
#endif

#if WDX_ENABLE_D4
    // From the adapter, as D2R's: the drawn pieces, the dyes and the poses
    // (d4_wem_export.h). The ORMs and recoloured maps it composes are media.
    if (auto* d4 = dynamic_cast<D4ModelAdapter*>(&source)) {
        result.formatId = "d4";
        wem::Document document;
        if (!ExportD4ToWem(*d4, provider, document, result.diagnostics,
                           options.composedMedia ? &result.media : nullptr, options.recolouredMediaOnly)) {
            result.error = "the Diablo IV model did not convert";
            return result;
        }
        result.document = std::move(document);
        finish(result);
        return result;
    }
#endif

#if WDX_ENABLE_OVERWATCH
    // From the adapter, as D4's: what shows of it and what it carries
    // (ow_wem_export.h).
    if (auto* ow = dynamic_cast<OwModelAdapter*>(&source)) {
        result.formatId = "ow";
        wem::Document document;
        if (!ExportOwToWem(*ow, options.bakePhysics, document, result.diagnostics)) {
            result.error = "the Overwatch model did not convert";
            return result;
        }
        result.document = std::move(document);
        finish(result);
        return result;
    }
#endif

    result.error = "this model did not come from a format WEM can be written from";
    return result;
}

namespace {

/// The triangles @p mesh draws, whatever its faces' corner counts.
u32 TrianglesOf(const wem::Mesh& mesh) {
    u32 triangles = 0;
    for (const u32 corners : mesh.faceSet().faceValence)
        triangles += corners > 2 ? corners - 2 : 0;
    return triangles;
}

/// LOD 0's name without `:`, plus `_LOD<n>`, within the 80 characters a
/// geoset's name has (`mdx/writer.cpp`).
std::string LodName(const std::string& base, u32 level) {
    constexpr usize kMax = 80;
    std::string name;
    for (const char c : base)
        if (c != ':')
            name += c;
    const std::string suffix = "_LOD" + std::to_string(level);
    if (name.size() + suffix.size() > kMax)
        name.resize(kMax - suffix.size());
    return name + suffix;
}

/// Every Section channel of mesh @p from, cloned onto mesh @p to with a fresh
/// id, and each clip's sub-tracks for it copied onto the clone.
void CloneSectionChannels(wem::Document& document, u32 model, u32 from, u32 to) {
    wem::AnimChannelTable& table = document.models[model].animChannels;
    std::vector<std::pair<u32, u32>> ids; // old -> new
    const usize count = table.channels.size();
    for (usize c = 0; c < count; ++c) {
        if (table.channels[c].target.kind != wem::TrackTarget::Kind::Section ||
            table.channels[c].target.mesh != from)
            continue;
        wem::AnimChannel clone = table.channels[c];
        clone.id = table.nextFreeId();
        clone.target.mesh = to;
        ids.emplace_back(table.channels[c].id, clone.id);
        table.add(clone);
    }
    if (ids.empty())
        return;
    for (wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (wem::SubTrackContainer& container : clip.containers) {
            const usize tracks = container.subTracks.size();
            for (usize t = 0; t < tracks; ++t) {
                for (const auto& [was, now] : ids) {
                    if (container.subTracks[t].channel != was)
                        continue;
                    wem::SubTrack copy = container.subTracks[t];
                    copy.channel = now;
                    container.subTracks.push_back(std::move(copy));
                }
            }
        }
    }
}

/// A World of Warcraft event: `fromM2` gives every one its `eventData`.
bool IsM2Event(const wem::Node& node) {
    return node.kind == wem::NodeKind::Event && !node.removed &&
           node.native.find("eventData") != nullptr;
}

/// Warcraft III takes only an event object its own tables name, and a World of
/// Warcraft event names a sound or effect of WoW's, so none is written.
void DropM2Events(wem::Document& document, wem::Diagnostics& diagnostics) {
    u32 dropped = 0;
    for (u32 m = 0; m < document.models.size(); ++m) {
        wem::Model& model = document.models[m];
        wem::NodeReferencers referencers;
        referencers.meshes = std::span<wem::Mesh>(model.meshes);
        referencers.channels = &model.animChannels;
        referencers.stages = &model.poseStages;
        referencers.physics = &model.physics;
        u32 removed = 0;
        for (u32 n = 0; n < model.nodes.size(); ++n) {
            if (!IsM2Event(model.nodes.nodes[n]))
                continue;
            const wem::RemoveResult result =
                wem::RemoveNode(model.nodes, n, wem::RemovePolicy::ReparentChildren,
                                wem::SkinPolicy::ReassignToParent, true, referencers);
            removed += result.removed ? 1u : 0u;
        }
        if (removed == 0)
            continue;
        const wem::NodeRemaps remaps = wem::CompactNodes(model.nodes, referencers, diagnostics);
        // `CompactNodes` takes a clip span, and this model's clips are not one.
        for (wem::Clip& clip : document.clips) {
            if (clip.model != m)
                continue;
            std::erase_if(clip.events, [&](wem::ClipEvent& event) {
                if (event.node >= remaps.nodes.size())
                    return false;
                event.node = remaps.nodes[event.node];
                return event.node == wem::kInvalidNode;
            });
            wem::RemapClipWorldNodes(clip, remaps.nodes);
        }
        dropped += removed;
    }
    if (dropped != 0) {
        diagnostics.warn(wem::DiagCode::NodeKindNotCarried,
                         std::to_string(dropped) +
                             " World of Warcraft events left out: Warcraft III takes only an "
                             "event object its own tables name",
                         wem::ElementRef(wem::ElementKind::Document, 0));
    }
}

/// The tracks that only restate their rest (`wem::DropRestTracks`), which is
/// what a track is left as once the clips it moved in are deleted. A StarCraft
/// II copy is judged by Warcraft III's rests, which play the file: by its own,
/// a CORN lane's zero went where Reforged reads 1.
void DropRestTracks(wem::Document& document, wem::Diagnostics& diagnostics) {
    wem::ExactKeyReport report;
    const wem::Game storage = wem::GameOf(document.defaultProfile);
    for (u32 m = 0; m < document.models.size(); ++m) {
        const wem::ExactKeyReport one = wem::DropRestTracks(
            document, m, storage == wem::Game::StarCraft ? wem::Game::Warcraft : storage);
        report.subTracksDropped += one.subTracksDropped;
        report.keysRemoved += one.keysRemoved;
    }
    if (report.subTracksDropped != 0) {
        diagnostics.info(wem::DiagCode::AnimTrackDropped,
                         std::to_string(report.subTracksDropped) + " track(s) of " +
                             std::to_string(report.keysRemoved) +
                             " key(s) left out: they only restate what plays without them",
                         wem::ElementRef(wem::ElementKind::Document, 0));
    }
}

} // namespace

MdxLodResult GenerateLodLadder(wem::Document& document, const wem::LodExport& setting,
                               const LodSimplifier& simplify, u32 version) {
    MdxLodResult result;
    if (!setting.generate) {
        if (setting.sourceHadLevels)
            result.line = "none: the source had them, and generating them is off";
        return result;
    }
    // Warcraft III reads a geoset's level from v900 (EDIT_MODE_MESH §6.4).
    if (version <= 800) {
        result.line = "none: a classic (v800) model has no levels";
        return result;
    }
    if (!simplify) {
        result.line = "none: this build has no simplifier";
        return result;
    }
    if (document.models.empty())
        return result;
    wem::Model& model = document.models.front();
    std::vector<u32> lod0;
    for (u32 m = 0; m < model.meshes.size(); ++m)
        if (model.meshes[m].lodLevel == 0)
            lod0.push_back(m);
    if (lod0.empty()) {
        result.line = "none: the model has no LOD 0 mesh";
        return result;
    }

    // Every mesh first, so a failure leaves the model as it was (the client
    // ignores an uneven ladder, so a partial one is worth nothing).
    std::vector<std::array<wem::Mesh, 3>> made(lod0.size());
    result.meshes.resize(lod0.size());
    for (usize i = 0; i < lod0.size(); ++i) {
        const wem::Mesh& source = model.meshes[lod0[i]];
        const u32 triangles = TrianglesOf(source);
        for (u32 level = 1; level <= 3; ++level) {
            LodReport& report = result.meshes[i][level - 1];
            const f32 ratio = setting.ratios[level - 1];
            const u32 target = static_cast<u32>(std::lround(static_cast<f64>(triangles) * ratio));
            wem::Mesh& out = made[i][level - 1];
            if (triangles < 8 || target >= triangles) {
                out = source;
                report.triangles = triangles;
            } else if (!simplify(source, std::max<u32>(target, 1u), setting.lockBorders, out,
                                 report)) {
                const std::string why = report.stoppedBecause;
                result.meshes.clear();
                result.line = "none: mesh '" + source.name + "' could not make LOD " +
                              std::to_string(level) + (why.empty() ? "" : " (" + why + ")");
                return result;
            } else if (out.sections.size() != source.sections.size()) {
                result.meshes.clear();
                result.line = "none: mesh '" + source.name +
                              "' changed its sections at LOD " + std::to_string(level);
                return result;
            }
            // What LOD 0's geoset is, the generated one is: material, flags,
            // colour, selection group and flags ride the sections. So does the
            // name `toMdx` writes, which is the section's when it has one.
            for (usize s = 0; s < out.sections.size(); ++s) {
                const wem::Extent bounds = out.sections[s].bounds;
                out.sections[s] = source.sections[s];
                out.sections[s].bounds = bounds;
                if (!out.sections[s].name.empty())
                    out.sections[s].name = LodName(source.sections[s].name, level);
            }
            out.lodLevel = level;
            out.name = LodName(source.name, level);
        }
    }

    // Appended after every LOD 0 mesh, level by level, so LOD 0 keeps its
    // geoset numbering.
    for (u32 level = 1; level <= 3; ++level) {
        for (usize i = 0; i < lod0.size(); ++i) {
            const u32 index = static_cast<u32>(model.meshes.size());
            model.meshes.push_back(std::move(made[i][level - 1]));
            CloneSectionChannels(document, 0, lod0[i], index);
        }
    }
    result.perLevel = static_cast<u32>(lod0.size());
    result.line = std::to_string(lod0.size()) +
                  " geoset(s) generated at each of LOD 1-3";
    return result;
}

/// The curve bake of SC2_CURVE_LIFT_DESIGN.md §3.5 over every model of
/// @p document: cut on the frame grid, then, on a path that writes a file and
/// with no reduction of its own to come, thinned at the reducer's default.
static void BakeSc2Curves(wem::Document& document, const WemStagingOptions& options,
                          const ExportProgress& progress, wem::Diagnostics& report) {
    for (u32 m = 0; m < document.models.size(); ++m) {
        const std::vector<wem::ClipChannels> made = wem::BakeCurves(document, m, {}, report);
        if (made.empty() || !options.thinBakedCurves || options.reduceKeys)
            continue;
        const auto keysIn = [&] {
            u64 count = 0;
            for (const wem::ClipChannels& scope : made)
                for (const wem::SubTrackContainer& container : document.clips[scope.clip].containers)
                    for (const wem::SubTrack& track : container.subTracks)
                        if (std::find(scope.channels.begin(), scope.channels.end(), track.channel) !=
                            scope.channels.end())
                            count += track.times.size();
            return count;
        };
        const u64 before = keysIn();
        // Both scopes: a clip `clipChannels` does not name falls back to
        // every channel, and would be thinned whole.
        wem::KeyReduceOptions thin;
        thin.clipChannels = made;
        for (const wem::ClipChannels& scope : made)
            thin.clips.push_back(scope.clip);
        thin.cancelled = [&progress] { return progress.Cancelled(); };
        wem::ReduceKeys(document, m, thin);
        report.info(wem::DiagCode::AnimTrackApproximated,
                    "baked curves thinned from " + std::to_string(before) + " to " + std::to_string(keysIn()) +
                        " keys, within 0.1% of the model's height");
    }
}

WemStagingResult PrepareWemExport(const wem::Document& document, wem::ProfileId profile,
                                  wem::Document& scratch, const WemStagingOptions& options,
                                  const wem::StageHooks* hooks) {
    const ExportProgress& progress = ProgressOr(options.progress);
    progress.Begin(ExportStage::Preparing);
    // The clips' physics (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §8.6): a game with
    // none bakes the clips the physics acts in when asked; a game with
    // switches plays a baked clip from its source unless asked for its keys.
    const wem::PhysicsCaps& caps = wem::Profile(profile).physics;
    // A game that runs its own physics bakes none of it. No game runs a soft
    // body, so a clip one acts in is baked for any (soft design §12).
    const std::vector<u32> unbaked =
        !caps.any() ? wem::UnbakedPhysicsClips(document)
                    : options.expandSoft ? wem::UnbakedSoftClips(document) : std::vector<u32>{};
    const bool bakesPhysics =
        options.bakePhysics && !unbaked.empty() && (options.bakeHooks != nullptr || options.bakeHooksFor);
    const bool restores = caps.switches && !options.bakedKeys &&
                          (bakesPhysics ||
                           std::any_of(document.clips.begin(), document.clips.end(), [](const wem::Clip& clip) {
                               return clip.physics.has_value() && clip.physics->baked.has_value();
                           }));
    // The bake, on a copy only when there is something to bake: a pose stage,
    // a layered clip for a game that plays one, or physics the target restates.
    const bool layers = std::any_of(document.models.begin(), document.models.end(),
                                    [](const wem::Model& model) { return !model.poseStages.empty(); }) ||
                        (wem::GameOf(profile) != wem::Game::StarCraft &&
                         std::any_of(document.clips.begin(), document.clips.end(),
                                     [](const wem::Clip& clip) { return clip.containers.size() > 1; })) ||
                        wem::NeedsPhysicsFit(document, profile) || bakesPhysics || restores;
    // A soft body's lumps go out as bones (soft design §12).
    const bool softens = options.expandSoft && wem::CarriesSoft(document);
    // A StarCraft II clip's curves go out as the lines the game plays, ahead
    // of everything that restates the document: a rig restated for another
    // game draws lines between a track's keys (SC2_CURVE_LIFT_DESIGN.md §3.5).
    const bool curves = wem::HoldsSc2Curves(document);
    wem::Document baked;
    wem::Diagnostics bakeReport;
    if (layers || softens || curves) {
        baked = document;
        // First, so it sees what the Bake button sees; and before the sources
        // go back, so a soft body's lumps' keys are there to take.
        if (bakesPhysics) {
            // A `.m2` clip runs once or loops as the game plays it, which the
            // table knows and the flag its import read does not.
            ::whiteout::models::cross::CrossM2Looping(baked);
            wem::BakeExportWatch watch;
            WatchExportBake(progress, watch);
            const u32 count =
                options.bakeHooksFor
                    ? wem::BakeForExport(baked, options.bakeHooksFor, options.bakeRuns, bakeReport, &unbaked, 0, &watch)
                    : wem::BakeForExport(baked, *options.bakeHooks, options.bakeRuns, bakeReport, &unbaked);
            if (progress.Cancelled()) {
                WemStagingResult stopped;
                stopped.error = "was not exported: the export was cancelled";
                return stopped;
            }
            bakeReport.info(wem::DiagCode::AnimStageBaked, "physics baked in " + std::to_string(count) + " clip(s)");
        }
        progress.Begin(ExportStage::Preparing);
        // Unbaked on the copy: the rule then reads each clip's own switches.
        if (restores) {
            // No game runs a soft body, so its lumps' keys are taken before the
            // sources go back. A bone used as a lump was keyed in place, and
            // goes back with them.
            if (softens) {
                const bool inPlace = std::any_of(baked.clips.begin(), baked.clips.end(), [](const wem::Clip& clip) {
                    return clip.physics.has_value() && clip.physics->baked.has_value() &&
                           !clip.physics->baked->softChannels.empty();
                });
                wem::ExpandSoftToBones(baked, profile, bakeReport);
                wem::DropSoftForProfile(baked, profile, bakeReport);
                if (inPlace)
                    bakeReport.warn(wem::DiagCode::AnimStageNotBaked,
                                    "soft bodies' bones used as they are go out from their source: Copy every bone "
                                    "keeps their motion in a file whose game runs the clip's physics");
            }
            wem::RestoreBakeSources(baked);
            // Settings a bake added to hold its record go with it: such a clip
            // was not set up, and the game's rule reads it as it was.
            for (wem::Clip& clip : baked.clips) {
                if (clip.physics && clip.physics->baked && clip.physics->baked->madeSettings)
                    clip.physics.reset();
                else if (clip.physics)
                    clip.physics->baked.reset();
            }
        }
        if (layers)
            wem::BakeStages(baked, profile, hooks, bakeReport);
        // After the bakes, so a clip the export baked has its lumps' tracks;
        // before the staging, so the bones' keys are crossed and reduced with
        // the rest.
        if (softens && wem::CarriesSoft(baked)) {
            wem::ExpandSoftToBones(baked, profile, bakeReport);
            wem::DropSoftForProfile(baked, profile, bakeReport);
        }
        if (curves)
            BakeSc2Curves(baked, options, progress, bakeReport);
    }
    if (!unbaked.empty() && !bakesPhysics)
        bakeReport.info(wem::DiagCode::AnimStageNotBaked,
                        "physics not baked in " + std::to_string(unbaked.size()) +
                            " clip(s): the export's Bake physics is off");
    if (restores)
        bakeReport.info(wem::DiagCode::AnimStageBaked,
                        "baked clips written from their source, with the game's physics");
    else if (const std::vector<u32> stale = wem::OutOfDateBakes(document); !stale.empty())
        bakeReport.warn(wem::DiagCode::AnimStageBaked,
                        std::to_string(stale.size()) + " baked clip(s) are out of date; written as their keys stand");
    WemStagingResult staged =
        StageWemDocument(layers || softens || curves ? baked : document, profile, scratch, options);
    staged.diagnostics.append(bakeReport);
    if (!staged.ok())
        return staged;
    if (staged.document == &baked) {
        scratch = std::move(baked);
        staged.document = &scratch;
    }

    // The crossings, where the staged copy has one: a clip of another game's
    // rule, or a storage the editor did not show it in.
    const wem::Game shown = wem::GameOf(document.defaultProfile);
    const wem::ReadRule rule = wem::RuleOf(wem::GameOf(profile));
    const bool crosses = shown != wem::GameOf(profile) ||
                         std::any_of(staged.document->clips.begin(), staged.document->clips.end(),
                                     [&](const wem::Clip& clip) { return clip.readRule != rule; });
    if (crosses && wem::GameOf(profile) != wem::Game::Diablo) {
        if (staged.document != &scratch) {
            scratch = *staged.document;
            staged.document = &scratch;
        }
        wem::ResampleForTarget(scratch, profile, shown, staged.diagnostics);
    }
    // Last, so the keys the bakes and the crossings added are reduced too.
    if (options.reduceKeys && !staged.document->models.empty()) {
        if (staged.document != &scratch) {
            scratch = *staged.document;
            staged.document = &scratch;
        }
        wem::KeyReduceOptions reduce = *options.reduceKeys;
        // Called as each clip is done, so the count arrives with the first.
        reduce.progress = [&progress](u32 done, u32 total) {
            if (done == 1)
                progress.Begin(ExportStage::ReducingKeys, total);
            progress.Step(done);
        };
        reduce.cancelled = [&progress] { return progress.Cancelled(); };
        for (u32 m = 0; m < scratch.models.size(); ++m) {
            progress.Begin(ExportStage::ReducingKeys);
            wem::KeyReduceReport report = wem::ReduceKeys(scratch, m, reduce);
            staged.diagnostics.append(report.diagnostics);
            if (m == 0)
                staged.keys = std::move(report);
        }
    }
    return staged;
}

/// Each model's bones of the written copy reduced at @p tier
/// (BONE_REDUCTION_RESEARCH.md §7.3), and what went said in @p out.
std::vector<D3ClipIntent> D3ClipIntents(const wem::Document& document) {
    struct Row {
        u32 tag;
        D3ClipIntent intent;
    };
    // `g_ActorAnimTagNames` @0x71010A79C0, in the order a clip two tags name
    // takes its intent (Hope walks and runs on one clip).
    static constexpr Row kRows[] = {
        {0x11000, D3ClipIntent::Stand},  {0x11070, D3ClipIntent::Walk},   {0x11060, D3ClipIntent::Run},
        {0x11090, D3ClipIntent::Attack}, {0x110a0, D3ClipIntent::Attack}, {0x110b0, D3ClipIntent::Attack},
        {0x110c0, D3ClipIntent::Attack}, {0x110c4, D3ClipIntent::Attack}, {0x110c7, D3ClipIntent::Attack},
        {0x110d0, D3ClipIntent::Attack}, {0x110e0, D3ClipIntent::Attack}, {0x110f0, D3ClipIntent::Attack},
        {0x11100, D3ClipIntent::Attack}, {0x11020, D3ClipIntent::StandHit}, {0x11010, D3ClipIntent::Death},
        {0x14010, D3ClipIntent::Death},  {0x14020, D3ClipIntent::Death},  {0x47100, D3ClipIntent::Birth},
        {0x47108, D3ClipIntent::Birth},  {0x64800, D3ClipIntent::Birth},
    };
    std::vector<D3ClipIntent> out(document.clips.size(), D3ClipIntent::None);
    for (const Row& row : kRows) {
        for (const wem::AnimSet& set : document.animSets) {
            const u32 first = set.baseAnimSet == wem::kInvalidIndex ? set.find(row.tag) : wem::kInvalidIndex;
            if (first >= out.size() || out[first] != D3ClipIntent::None)
                continue;
            // The tag names the first permutation; the rest follow it.
            const i64 anim = document.clips[first].native.value("animSnoId", -1);
            for (u32 c = first; c < out.size() && document.clips[c].model == document.clips[first].model &&
                                (c == first || document.clips[c].native.value("animSnoId", -1) == anim);
                 ++c)
                if (out[c] == D3ClipIntent::None)
                    out[c] = row.intent;
        }
    }
    for (u32 c = 0; c < out.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (out[c] != D3ClipIntent::None || clip.looping)
            continue;
        std::string word;
        for (const char ch : clip.name + "_") {
            if (std::isalpha(static_cast<unsigned char>(ch))) {
                word += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                continue;
            }
            if (word == "spawn")
                out[c] = D3ClipIntent::Birth;
            word.clear();
        }
    }
    return out;
}

namespace {

void RenameD3Clips(wem::Document& document, wem::Diagnostics& out) {
    // The M3 export's words, spelt as Warcraft III spells them.
    static constexpr const char* kNames[] = {"", "Stand", "Walk", "Walk Fast", "Attack", "Stand Hit", "Death", "Birth"};
    const std::vector<D3ClipIntent> intents = D3ClipIntents(document);
    std::map<std::string, u32> seen;
    u32 renamed = 0;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        wem::Clip& clip = document.clips[c];
        // The model's own: an attached one's go in as its global loops.
        if (intents[c] == D3ClipIntent::None || wem::IsGlobalLoop(clip) ||
            (clip.model != 0 && clip.model != wem::kInvalidIndex))
            continue;
        const std::string name = kNames[static_cast<u32>(intents[c])];
        const u32 n = seen[name]++;
        clip.name = n == 0 ? name : name + " - " + std::to_string(n);
        ++renamed;
    }
    if (renamed != 0)
        out.info(wem::DiagCode::LossyKindConversion,
                 std::to_string(renamed) +
                     " clip(s) renamed to Warcraft III's words by the tag their actor plays them on");
}

} // namespace

void CrossD3SequenceNames(wem::Document& document, wem::Diagnostics& out) {
    if (wem::GameOf(document.defaultProfile) == wem::Game::Diablo)
        RenameD3Clips(document, out);
}

void ReduceExportBones(wem::Document& document, u32 tier, wem::Diagnostics& out) {
    for (u32 m = 0; m < document.models.size(); ++m) {
        const wem::skinning::BoneReducePlan plan =
            wem::skinning::PlanBoneReduction(document, m, wem::skinning::BoneReduceTier(tier));
        if (!wem::skinning::ApplyBoneReduction(document, m, plan))
            continue;
        char line[160];
        std::snprintf(line, sizeof(line), "%u of %u bones taken out, the vertices %.3f off on average, %.3f at most",
                      static_cast<unsigned>(plan.dropped.size()), static_cast<unsigned>(plan.bonesBefore),
                      static_cast<double>(plan.rms), static_cast<double>(plan.worst));
        out.info(wem::DiagCode::Unspecified, line);
    }
}

MdxExportResult ConvertWemToMdx(const wem::Document& document, const MdxExportOptions& options) {
    MdxExportResult result;

    // Asked for either HD profile, a document that carries the other alone is
    // written from the set it has: the two are one file.
    const wem::ProfileId profile = Wc3WrittenProfile(document, options.profile);
    const u32 version = MdxVersionForWemProfile(profile);
    if (version == 0) {
        result.error = std::string(wem::Profile(profile).displayName) +
                       " is not a Warcraft III profile";
        return result;
    }

    WemStagingOptions staging;
    staging.skinProfile = options.skinProfile;
    staging.reduceKeys = options.reduceKeys;
    staging.thinBakedCurves = true;
    staging.bakePhysics = options.bakePhysics;
    staging.bakeHooks = options.bakeHooks;
    staging.bakeHooksFor = options.bakeHooksFor;
    staging.bakeRuns = options.bakeRuns;
    staging.progress = options.progress;
    if (options.rescale) {
        // The profile the GEOMETRY belongs to, which is not the one being
        // written: the derive below restates a material set and never touches a
        // vertex. `defaultProfile` is what every importer stamps and the only
        // thing that answers the question.
        staging.rescale = wem::RescaleFactorBetween(document.defaultProfile, profile);
    }

    // MDX holds one model, so the actors a Diablo III actor spawns onto itself
    // as it appears (Hope's and Fate's wings, `*_angelWings_model`) go into it,
    // while both rigs are explicit binds: the restatement to pivots parks a
    // hardpoint's frame in its keys, and a placement after it applied the
    // frame twice (the wings hung a spine's height above Hope's back).
    const bool diablo = wem::GameOf(document.defaultProfile) == wem::Game::Diablo;
    const auto spawnsActors = [](const wem::Document& doc) {
        if (doc.models.size() < 2)
            return false;
        for (const wem::Node& node : doc.models.front().nodes.nodes)
            if (const auto* attachment = std::get_if<wem::AttachmentPayload>(&node.payload))
                if (attachment->model != wem::kInvalidIndex)
                    return true;
        return false;
    };
    const wem::Document* source = &document;
    wem::Document inlined;
    if (diablo && spawnsActors(document)) {
        inlined = document;
        result.diagnostics.append(wem::InlineAttachedModels(inlined, 0).diagnostics);
        source = &inlined;
    }

    wem::Document scratch;
    const WemStagingResult staged =
        PrepareWemExport(*source, profile, scratch, staging, options.stageHooks);
    result.diagnostics.append(staged.diagnostics);
    if (!staged.ok()) {
        result.error = "this model " + staged.error;
        return result;
    }
    result.derived = staged.derived;
    result.scale = staged.rescaled;
    result.keys = staged.keys;

    // World of Warcraft's particle emitters, animation, attachment names and
    // lights become Warcraft III's, and its events leave, in the staged
    // document, where every length is already Warcraft III's.
    const wem::Document* toWrite = staged.document;
    const auto writable = [&]() -> wem::Document& {
        if (toWrite != &scratch) {
            scratch = *toWrite;
            toWrite = &scratch;
        }
        return scratch;
    };
    const auto carriesM2Emitters = [](const wem::Document& doc) {
        for (const wem::Model& model : doc.models)
            for (const wem::Node& node : model.nodes.nodes)
                if (node.kind == wem::NodeKind::M2ParticleEmitter)
                    return true;
        return false;
    };
    const auto carriesM2Sequences = [](const wem::Document& doc) {
        for (const wem::Clip& clip : doc.clips)
            if (clip.native.find("animationId") != nullptr)
                return true;
        return false;
    };
    const auto carriesSc2Emitters = [](const wem::Document& doc) {
        for (const wem::Model& model : doc.models)
            for (const wem::Node& node : model.nodes.nodes)
                if ((node.kind == wem::NodeKind::Sc2ParticleEmitter || node.kind == wem::NodeKind::Sc2RibbonEmitter) &&
                    !node.removed)
                    return true;
        return false;
    };
    // The host's crossing first (PopcornFX effects, Reforged only); what it
    // leaves an M2 emitter goes on to PRE2, and a StarCraft II one stays a
    // helper. A Diablo III model's effects are nodes of nothing WEM holds, so
    // only the host can find them.
    if (options.crossParticles && version >= 1800 &&
        (carriesM2Emitters(*toWrite) || diablo || carriesSc2Emitters(*toWrite))) {
        options.crossParticles(writable(), result.diagnostics);
    }
    if (carriesM2Emitters(*toWrite)) {
        ::whiteout::models::cross::M2EmitterOptions emitterOptions;
        emitterOptions.textureMean = options.textureMean;
        const ::whiteout::models::cross::M2EmitterReport emitters =
            ::whiteout::models::cross::CrossM2Emitters(writable(), emitterOptions);
        result.diagnostics.append(emitters.diagnostics);
    }
    if (carriesM2Sequences(*toWrite)) {
        result.diagnostics.append(
            ::whiteout::models::cross::CrossM2Sequences(writable()).diagnostics);
    }
    // The source's game: the staged copy is already Warcraft III's.
    if (diablo && !toWrite->clips.empty())
        RenameD3Clips(writable(), result.diagnostics);
    const auto carriesM2Attachments = [](const wem::Document& doc) {
        for (const wem::Model& model : doc.models)
            for (const wem::Node& node : model.nodes.nodes)
                if (node.kind == wem::NodeKind::Attachment &&
                    node.native.find("m2AttachmentId") != nullptr)
                    return true;
        return false;
    };
    if (carriesM2Attachments(*toWrite)) {
        result.diagnostics.append(
            ::whiteout::models::cross::CrossM2Attachments(writable()).diagnostics);
    }
    const auto carriesM2Events = [](const wem::Document& doc) {
        for (const wem::Model& model : doc.models)
            if (std::any_of(model.nodes.nodes.begin(), model.nodes.nodes.end(), IsM2Event))
                return true;
        return false;
    };
    if (carriesM2Events(*toWrite))
        DropM2Events(writable(), result.diagnostics);
    const auto carriesWowLights = [](const wem::Document& doc) {
        for (const wem::Model& model : doc.models)
            for (const wem::Node& node : model.nodes.nodes)
                if (node.kind == wem::NodeKind::Light && (node.native.find("wmoLightSource") != nullptr ||
                                                          node.native.find("m2LightType") != nullptr))
                    return true;
        return false;
    };
    if (carriesWowLights(*toWrite)) {
        result.diagnostics.append(::whiteout::models::cross::CrossM2Lights(writable()).diagnostics);
    }
    // MDX holds one model, so a WMO's doodads go into it, every crossing above
    // already made.
    const auto carriesDoodads = [](const wem::Document& doc) {
        if (doc.models.size() < 2)
            return false;
        for (const wem::Node& node : doc.models.front().nodes.nodes)
            if (const auto* attachment = std::get_if<wem::AttachmentPayload>(&node.payload))
                if (attachment->model != wem::kInvalidIndex && node.native.find("wmoDoodad") != nullptr)
                    return true;
        return false;
    };
    if (carriesDoodads(*toWrite)) {
        result.diagnostics.append(wem::InlineAttachedModels(writable(), 0).diagnostics);
    }
    // A file for the classic game has no CORN chunk; its PopcornFX emitters go
    // out as helpers. Only here: the in-memory view of an SD look keeps them.
    const auto carriesCorn = [](const wem::Document& doc) {
        for (const wem::Model& model : doc.models)
            for (const wem::Node& node : model.nodes.nodes)
                if (node.kind == wem::NodeKind::Wc3CornEmitter && !node.removed)
                    return true;
        return false;
    };
    if (version <= 800 && carriesCorn(*toWrite))
        wem::RetireNodesUnwritableAt(writable(), version, result.diagnostics);
    // Warcraft III runs no cloth: the file goes without its cage, a cloth baked
    // in full detail as bones made from its drivers. The viewport keeps the
    // cage, a hidden geoset the edit actor numbers one per section.
    if (wem::CarriesCloth(*toWrite)) {
        // Past the export's key reduction, which would still be named. The
        // bones are thinned by its ε themselves: it measures a bone by how far
        // its vertices move, and a Diablo III cloth's sit on their bone, so it
        // would take every turn their normals need.
        ProgressOr(options.progress).Begin(ExportStage::Preparing);
        wem::ExpandClothToBones(writable(), profile, result.diagnostics,
                                {options.clothDetail, options.reduceKeys ? &*options.reduceKeys : nullptr});
        wem::DropClothForProfile(writable(), profile, result.diagnostics);
    }
    // After the cloth, whose made bones it may thin too.
    if (options.reduceBones) {
        ProgressOr(options.progress).Begin(ExportStage::Preparing);
        ReduceExportBones(writable(), *options.reduceBones, result.diagnostics);
    }
    // What editing leaves behind, before the file is numbered: an event object
    // whose animations were deleted, and the tracks that moved only in them.
    // The second before the ladder, which clones a geoset's tracks.
    if (wem::CarriesUnfiredEvents(*toWrite))
        wem::DropUnfiredEvents(writable(), result.diagnostics);
    if (!toWrite->clips.empty())
        DropRestTracks(writable(), result.diagnostics);
    // A bone every vertex binds and an animation, which an authored model may
    // not have yet; before the ladder, whose levels take their mesh's skin.
    if (wem::NeedsGameMinimum(*toWrite, profile))
        wem::AddGameMinimum(writable(), profile, result.diagnostics);

    // The ladder, on the staged copy and never on the document
    // (EDIT_MODE_MODELLING_DESIGN.md §8.3).
    if (!toWrite->models.empty()) {
        const wem::LodExport setting = options.lodExport.value_or(toWrite->models.front().lodExport);
        const bool generates = setting.generate && version > 800 && static_cast<bool>(options.simplifyLod);
        // Only a ladder that will be made costs the copy; otherwise the call
        // says why there is none.
        wem::Document none;
        result.lods = GenerateLodLadder(generates ? writable() : none, setting, options.simplifyLod,
                                        version);
    }

    // The names the export's dialog gave, over every rename above.
    if (CarriesExportClipNames(*toWrite))
        ApplyExportClipNames(writable());

    wem::MdxConverter converter;
    wem::Result<::whiteout::mdx::Model> converted =
        converter.toMdx(*toWrite, profile, version);
    result.diagnostics.append(converted.diagnostics);
    if (!converted.ok()) {
        result.error = "the conversion to a Warcraft III model failed";
        return result;
    }
    result.model = converted.take();
    // What the written model need not hold goes, and what Warcraft III's loader
    // refuses is repaired, each said. Here and not in `toMdx`, which the view
    // draws a document through by the numbers these would move. `toMdx` writes
    // a material a slot, so one nothing draws with is among them.
    // Its textures stay as `toMdx` numbered them, one per document texture: a
    // host that writes their files joins the two by index, and prunes after.
    wem::FinishMdxExport(*result.model, result.diagnostics);
    return result;
}

M3ExportResult ConvertWemToM3(const wem::Document& document, const M3ExportOptions& options) {
    M3ExportResult result;

    // One container, two version ranges: a v30 file imports back as Heroes of
    // the Storm (`ProfileForVersion`), so a StarCraft II export must stay at
    // the game's own ceiling.
    u32 version = 0;
    if (options.profile == wem::ProfileId::Sc2) {
        version = 29;
    } else if (options.profile == wem::ProfileId::Heroes) {
        version = 30;
    }
    if (version == 0) {
        result.error = std::string(wem::Profile(options.profile).displayName) +
                       " is not a StarCraft II profile";
        return result;
    }

    WemStagingOptions staging;
    staging.skinProfile = options.skinProfile;
    staging.reduceKeys = options.reduceKeys;
    staging.thinBakedCurves = true;
    staging.bakedKeys = options.bakedKeys;
    staging.bakePhysics = options.bakePhysics;
    staging.bakeHooksFor = options.bakeHooksFor;
    staging.bakeRuns = options.bakeRuns;
    staging.progress = options.progress;
    if (options.rescale) {
        staging.rescale = wem::RescaleFactorBetween(document.defaultProfile, options.profile);
    }

    wem::Document scratch;
    const WemStagingResult staged =
        PrepareWemExport(document, options.profile, scratch, staging, options.stageHooks);
    result.diagnostics.append(staged.diagnostics);
    if (!staged.ok()) {
        result.error = "this model " + staged.error;
        return result;
    }
    result.derived = staged.derived;
    result.scale = staged.rescaled;
    result.keys = staged.keys;

    // Warcraft III's emitter systems become StarCraft II's in the staged
    // document, where every length is already StarCraft II's.
    const wem::Document* toWrite = staged.document;
    if (options.warcraftEmitters) {
        if (staged.document != &scratch)
            scratch = *staged.document;
        ::whiteout::models::cross::Wc3EmitterOptions emitters = *options.warcraftEmitters;
        emitters.lengthScale = staged.rescaled;
        // PopcornFX nodes first: a node placed here is no `CORN` node when the
        // crossing below counts what it drops.
        if (options.crossCorn) {
            const auto crossings = options.crossCorn(scratch, result.diagnostics);
            if (!crossings.empty())
                result.diagnostics.append(
                    ::whiteout::models::cross::PlaceSc2Records(scratch, crossings, emitters).diagnostics);
        }
        result.emitters = ::whiteout::models::cross::CrossWc3Emitters(scratch, emitters);
        result.diagnostics.append(result.emitters->diagnostics);
        toWrite = &scratch;
    }
    // `.m3` holds one model as `.mdx` does: a Diablo III actor's spawned models
    // go into it (ConvertWemToMdx), under their attachment, its bind explicit.
    if (wem::GameOf(document.defaultProfile) == wem::Game::Diablo && toWrite->models.size() > 1) {
        if (toWrite != &scratch)
            scratch = *toWrite;
        result.diagnostics.append(wem::InlineAttachedModels(scratch, 0).diagnostics);
        toWrite = &scratch;
    }
    // The names the export's dialog gave, over the host's renames.
    if (CarriesExportClipNames(*toWrite)) {
        if (toWrite != &scratch)
            scratch = *toWrite;
        ApplyExportClipNames(scratch);
        toWrite = &scratch;
    }
    if (options.reduceBones) {
        if (toWrite != &scratch)
            scratch = *toWrite;
        ProgressOr(options.progress).Begin(ExportStage::Preparing);
        ReduceExportBones(scratch, *options.reduceBones, result.diagnostics);
        toWrite = &scratch;
    }
    // A bone every vertex binds and an animation, which an authored model may
    // not have yet (ConvertWemToMdx).
    if (wem::NeedsGameMinimum(*toWrite, options.profile)) {
        if (toWrite != &scratch)
            scratch = *toWrite;
        wem::AddGameMinimum(scratch, options.profile, result.diagnostics);
        toWrite = &scratch;
    }
    // A bone the editor relinked goes out under new animation ids.
    const bool relinked = std::any_of(toWrite->models.begin(), toWrite->models.end(), [](const wem::Model& model) {
        return std::any_of(model.nodes.nodes.begin(), model.nodes.nodes.end(), [](const wem::Node& node) {
            return node.native.value(wem::kNodeRelinked, 0) != 0;
        });
    });
    if (relinked) {
        if (toWrite != &scratch)
            scratch = *toWrite;
        if (const u32 moved = RenumberRelinkedChannels(scratch))
            result.diagnostics.info(wem::DiagCode::Unspecified,
                                    std::to_string(moved) +
                                        " channel(s) of relinked bones written under new animation ids: a shared "
                                        ".m3a keyed by their old ones no longer moves them");
        toWrite = &scratch;
    }

    wem::M3Converter converter;
    wem::M3ExportSettings settings;
    settings.exactPasses = options.exactPasses;
    settings.textureAlphaClasses = options.textureAlphaClasses;
    settings.effectNodeBones = options.effectNodeBones;
    wem::Result<::whiteout::m3::Model> converted =
        converter.toM3(*toWrite, options.profile, version, settings, &result.map);
    result.diagnostics.append(converted.diagnostics);
    if (!converted.ok()) {
        result.error = "the conversion to a StarCraft II model failed";
        return result;
    }
    result.model = converted.take();
    if (options.keepStagedDocument)
        result.staged = *toWrite;
    return result;
}

void WatchExportBake(const ExportProgress& progress, wem::BakeExportWatch& watch) {
    watch.progress = [&progress, reducing = false](bool nowReducing, u32 done, u32 total) mutable {
        if (done == 0 || nowReducing != reducing)
            progress.Begin(nowReducing ? ExportStage::ReducingKeys : ExportStage::BakingPhysics, total);
        reducing = nowReducing;
        progress.Step(done);
    };
    watch.cancelled = [&progress] { return progress.Cancelled(); };
}

u32 ApplyExportClipNames(wem::Document& document) {
    u32 named = 0;
    for (wem::Clip& clip : document.clips) {
        const auto entry = std::find_if(clip.native.entries.begin(), clip.native.entries.end(),
                                        [](const wem::NativeBag::Entry& e) { return e.name == kExportClipName; });
        if (entry == clip.native.entries.end())
            continue;
        if (!entry->text.empty()) {
            clip.name = entry->text;
            ++named;
        }
        clip.native.entries.erase(entry);
    }
    return named;
}

bool CarriesExportClipNames(const wem::Document& document) {
    return std::any_of(document.clips.begin(), document.clips.end(),
                       [](const wem::Clip& clip) { return clip.native.find(kExportClipName) != nullptr; });
}

u32 RenumberRelinkedChannels(wem::Document& document) {
    u32 moved = 0;
    for (u32 m = 0; m < document.models.size(); ++m) {
        wem::Model& model = document.models[m];
        std::map<u32, u32> renamed;
        for (u32 c = 0; c < model.animChannels.channels.size(); ++c) {
            const wem::TrackTarget& target = model.animChannels.channels[c].target;
            if (target.kind != wem::TrackTarget::Kind::Node || target.node >= model.nodes.size() ||
                static_cast<u8>(target.channel) > static_cast<u8>(wem::Channel::Scale) ||
                model.nodes.nodes[target.node].native.value(wem::kNodeRelinked, 0) == 0)
                continue;
            // One at a time: the next free id is past the one just given.
            const u32 fresh = model.animChannels.nextFreeId();
            renamed[model.animChannels.channels[c].id] = fresh;
            model.animChannels.channels[c].id = fresh;
        }
        if (renamed.empty())
            continue;
        moved += static_cast<u32>(renamed.size());
        for (wem::Clip& clip : document.clips) {
            if (clip.model != m)
                continue;
            for (wem::SubTrackContainer& container : clip.containers)
                for (wem::SubTrack& track : container.subTracks)
                    if (const auto it = renamed.find(track.channel); it != renamed.end())
                        track.channel = it->second;
        }
        for (wem::TrackSet& set : model.trackSets)
            for (u32& channel : set.channels)
                if (const auto it = renamed.find(channel); it != renamed.end())
                    channel = it->second;
    }
    return moved;
}

bool WriteWemDocument(const wem::Document& document, const std::filesystem::path& path,
                      wem::Diagnostics* diagnostics, std::string* error) {
    wem::Writer writer;
    const bool ok = writer.write(PathToUtf8(path), document);
    if (diagnostics)
        diagnostics->append(writer.diagnostics());
    if (!ok && error)
        *error = "could not write '" + PathToUtf8(path) + "'";
    return ok;
}

} // namespace whiteout::flakes::io

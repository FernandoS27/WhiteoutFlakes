// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "m3_export.h"
#include "pose_stage_physics.h"

#include "corn_fit.h"
#include "corn_flipbook_texture.h"

#include "attachment_points.h"
#include "color_math.h"
#include "d3_surface_bake.h"
#include "export_text.h"
#include "export_texture_set.h"
#include "pbr_encode.h"
#include "sequence_video.h"
#include "texture_bakes.h"
#include "texture_codec.h"
#include "texture_io.h"
#include "wc3_attachment_names.h"
#include "wc3_to_sc2_export.h"

#include "io/d3/d3_types.h"
#include "io/file_content_provider.h"
#include "io/mdx_model_adapter.h"
#include "io/ow/ow_wem_maps.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_replaceables.h"
#include "io/storage/casc_source.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/event_data.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/cross/m2_wc3_sequences.h>
#include <whiteout/models/cross/mdx_m3_effects.h>
#include <whiteout/models/cross/wc3_sc2_emitters.h>
#include <whiteout/models/m3/engine_compat.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/anim/crossing.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/inline_models.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <unordered_set>
#include <variant>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace fs = std::filesystem;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

/// Where a `.m3` names its textures. Every one of 9,397 texture paths across
/// 900 shipped models is `Assets/Textures/<file>` -- three segments, never
/// deeper and never bare -- because the path is resolved against the mod root,
/// not against the model. Writing the bare file name, as this did, resolved to
/// nothing: every layer fell back to the engine's null texture, and a diffuse
/// that reads back black with a zero alpha is a whole model painted in its
/// team colour. It doubles as the directory the files are written into.
constexpr const char* kTextureDir = "Assets/Textures/";

/// Where a child model is written, as the model particle names it: the
/// `Assets/<category>/<file>` shape shipped `PAR_` model paths take, beside
/// the textures' `Assets/Textures/`.
constexpr const char* kSpawnedModelDir = "Assets/Models/";
/// A host's mark (`NativeBag` key) on an event object a StarCraft set added
/// from Warcraft III wrote in (`CrossWc3EffectsToSc2`): the export leaves it.
constexpr const char* kSc2WrittenIn = "sc2WrittenIn";
/// And on an attachment point whose model that set carries: 1 written into
/// the model, 2 drawn by a model particle of its own.
constexpr const char* kSc2ChildWritten = "sc2ChildWritten";
constexpr i64 kChildWrittenIn = 1;
constexpr i64 kChildParticle = 2;

bool IsSc2Record(wem::NodeKind kind) {
    return kind == wem::NodeKind::Sc2ParticleEmitter || kind == wem::NodeKind::Sc2RibbonEmitter;
}

bool IsWc3Effect(wem::NodeKind kind) {
    return kind == wem::NodeKind::Wc3ParticleEmitter1 || kind == wem::NodeKind::Wc3ParticleEmitter2 ||
           kind == wem::NodeKind::Wc3RibbonEmitter || kind == wem::NodeKind::Wc3CornEmitter;
}
/// A child model's own children are followed this deep, and no further.
constexpr int kMaxSpawnDepth = 2;

/// Where StarCraft II's War3 (Mod) keeps the Warcraft III textures it ships,
/// each flattened to `war3_<name>.dds`.
constexpr const char* kWar3ModTextureDir = "mods/war3.sc2mod/base.sc2assets/assets/textures/";

/// The path the team-glow mask is named by in the written model.
constexpr const char* kTeamGlowMaskPath = "ReplaceableTextures/TeamGlow/TeamGlowMask.blp";

/// What one export chain shares: the model asked for, and every child model
/// its emitters spawn or its attachment points carry, however deep.
struct M3ExportChain {
    /// The directory every written model's `Assets/...` paths resolve under:
    /// the first model's own folder.
    fs::path assetRoot;
    /// The child models written, by lower-cased source path, so a model two
    /// parents name is written once. Held empty while one is written, so a
    /// model that names itself stops.
    std::map<std::string, std::string> spawnedModels;
    /// Each baked map written, with its bake's `BakeDigest`: a child baking
    /// the same map from the same textures (a building's birth and death)
    /// finds it already there.
    std::map<fs::path, u64> bakedWritten;
};

M3ExportReport ExportInChain(const M3ExportRequest& request, M3ExportChain& chain, int depth);

/// A PopcornFX renderer's texture as `corn_fit::RippleSpacing` reads it: its
/// light in 33 rings from the centre to the edge, an added sprite's colour
/// times alpha, a blended one's alpha, one that never reads alpha its colour.
/// @p paths are read here, on the export's thread: the fit asks from threads
/// of its own, and a read off the provider's pump thread waits for that
/// thread to pump, which a headless export's never does while the fit runs.
/// A path not among them is read when asked.
corn_fit::SpriteProfile CornSpriteProfile(io::IContentProvider& provider,
                                          const std::vector<std::string>& paths) {
    struct Memo {
        std::mutex mutex;
        std::map<std::string, std::optional<tx::Texture>> decoded;
        std::map<std::pair<std::string, corn_read::Blend>, std::optional<std::vector<f64>>> read;
    };
    const auto decode = [&provider](const std::string& path) -> std::optional<tx::Texture> {
        // As the export names it: without the mod a renderer bakes in.
        std::string readable = path;
        const std::string lower = export_text::Lower(path);
        if (const std::size_t mod = lower.find(".w3mod/");
            lower.rfind('_', 0) == 0 && mod != std::string::npos)
            readable = path.substr(mod + 7);
        TextureDecode decoded = ReadDecodedTexture(provider, ContentRefForKey(readable));
        if (!decoded.texture || decoded.texture->width() == 0 || decoded.texture->height() == 0)
            return std::nullopt;
        decoded.texture->format(tx::PixelFormat::RGBA8);
        return std::move(decoded.texture);
    };
    auto memo = std::make_shared<Memo>();
    for (const std::string& path : paths)
        memo->decoded.emplace(path, decode(path));
    return [decode, memo](const std::string& path,
                          corn_read::Blend blend) -> std::optional<std::vector<f64>> {
        std::lock_guard lock(memo->mutex);
        if (const auto it = memo->read.find({path, blend}); it != memo->read.end())
            return it->second;
        std::optional<std::vector<f64>>& out = memo->read[{path, blend}];
        auto texture = memo->decoded.find(path);
        if (texture == memo->decoded.end())
            texture = memo->decoded.emplace(path, decode(path)).first;
        if (!texture->second)
            return out;
        const u32 w = texture->second->width(), h = texture->second->height();
        const std::span<const u8> px = texture->second->mipData(0);
        constexpr int kRings = 32;
        std::vector<f64> sum(kRings + 1, 0.0), count(kRings + 1, 0.0);
        for (u32 y = 0; y < h; ++y)
            for (u32 x = 0; x < w; ++x) {
                const f64 dx = (x + 0.5) / w - 0.5, dy = (y + 0.5) / h - 0.5;
                const int ring =
                    static_cast<int>(std::lround(std::sqrt(dx * dx + dy * dy) * 2.0 * kRings));
                if (ring > kRings)
                    continue;
                const u8* t = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
                const f64 rgb = (t[0] + t[1] + t[2]) / (3.0 * 255.0), a = t[3] / 255.0;
                sum[ring] += blend == corn_read::Blend::Add          ? rgb * a
                             : blend == corn_read::Blend::NoAlphaAdd ? rgb
                                                                     : a;
                count[ring] += 1.0;
            }
        std::vector<f64> profile;
        for (int r = 0; r <= kRings; ++r)
            profile.push_back(count[r] > 0.0 ? sum[r] / count[r] : 0.0);
        out = std::move(profile);
        return out;
    };
}

// ---------------------------------------------------------------------------
// Diablo III alpha chains
// ---------------------------------------------------------------------------

/// A `Legacy.fx` combine code is two decimal digits: the tens name the
/// operation and the units its output gain.
constexpr u32 kCombineCodeBase = 10;
/// Tens of a modulate.
constexpr u32 kCombineModulate = 2;
/// Tens of a replace.
constexpr u32 kCombineReplace = 0;

/// The output gain a modulate's units state: x2 for 4 and 6, x4 for 5 and 7.
f32 ModulateGain(u32 units) {
    if (units == 4 || units == 6)
        return 2.0f;
    if (units == 5 || units == 7)
        return 4.0f;
    return 1.0f;
}

/// The alpha combine code of every live chain stage of @p pass, in chain order:
/// the K-th surviving stage IS the K-th stage of the WEM chain, by the same walk
/// d3_core's import does. Zero for a stage that states only a colour op.
std::vector<u32> AlphaCombineCodes(const wem::native::D3RenderState& pass) {
    const auto tagOf = [&pass](u32 id) -> const wem::native::D3ShaderTagValue* {
        for (const wem::native::D3ShaderTagValue& tag : pass.shaderParams) {
            if (tag.tagId == id)
                return &tag;
        }
        return nullptr;
    };
    std::vector<u32> codes;
    for (std::size_t s = 0; s < pass.textureStages.size() && s < io::kD3MaxChainStages; ++s) {
        if (pass.textureStages[s].contentStage == 0)
            continue;
        const auto* rgb = tagOf(io::kD3TagStageColor + static_cast<u32>(s));
        const auto* alpha = tagOf(io::kD3TagStageAlpha + static_cast<u32>(s));
        if (rgb == nullptr && alpha == nullptr)
            continue;
        codes.push_back(alpha != nullptr ? alpha->value : 0u);
    }
    return codes;
}

/// Which stages multiply into a material's alpha, and what the product gains.
struct AlphaChain {
    struct Contributor {
        std::size_t stage;
        bool isStatic;
    };
    std::vector<Contributor> contributors;
    /// Of the contributors, the ones a bake can merge: textured, unmoving.
    std::vector<std::size_t> statics;
    f32 gain = 1.0f;
};

/// Only the modulate family merges; an add or a mid-chain replace does not
/// commute with the product, and the material keeps the declarative crossing.
std::optional<AlphaChain> PlanAlphaChain(const std::vector<u32>& codes,
                                         const wem::CombinersBody& body,
                                         const wem::CommonMaterial& common) {
    AlphaChain chain;
    for (std::size_t i = 0; i < codes.size(); ++i) {
        const u32 code = codes[i];
        if (code == 0)
            continue;
        const u32 op = code / kCombineCodeBase;
        const u32 units = code % kCombineCodeBase;
        // A LEADING replace is a modulate against the neutral head. Anything
        // else — the add, the erosion tail — does not commute with a merge.
        if (!(op == kCombineModulate || (op == kCombineReplace && chain.contributors.empty())))
            return std::nullopt;
        if (op == kCombineModulate)
            chain.gain *= ModulateGain(units);
        const wem::CombinerStage& stage = body.stages[i];
        bool isStatic = stage.input.hasTexture() && stage.input.uvTransform.isIdentity();
        for (const wem::MaterialFeature& feature : common.features) {
            if (feature.layer == static_cast<u32>(i) && feature.uvAnimation() != nullptr)
                isStatic = false;
        }
        chain.contributors.push_back({i, isStatic});
    }
    for (const AlphaChain::Contributor& c : chain.contributors) {
        if (c.isStatic)
            chain.statics.push_back(c.stage);
    }
    return chain;
}

/// The carrier takes the product, every other static contributor becomes the
/// identity, and a dynamic contributor's doubling now lives in the bake.
void RewriteAlphaChain(wem::CombinersBody& body, const AlphaChain& chain, u32 bakedIndex) {
    const std::vector<std::size_t>& statics = chain.statics;
    std::size_t carrier = statics.size();
    for (std::size_t k = 0; k < statics.size(); ++k) {
        if (body.stages[statics[k]].rgb == wem::CombinerOp::Pass) {
            carrier = k;
            break;
        }
    }
    for (std::size_t k = 0; k < statics.size(); ++k) {
        if (k != carrier)
            body.stages[statics[k]].alpha = wem::CombinerOp::Pass;
    }
    if (carrier < statics.size()) {
        wem::CombinerStage& stage = body.stages[statics[carrier]];
        stage.input = wem::TextureInput{};
        stage.input.texture = bakedIndex;
        stage.alpha = wem::CombinerOp::Mod;
    } else {
        wem::CombinerStage stage;
        stage.input.texture = bakedIndex;
        stage.rgb = wem::CombinerOp::Pass;
        stage.alpha = wem::CombinerOp::Mod;
        body.stages.push_back(std::move(stage));
    }
    for (const AlphaChain::Contributor& c : chain.contributors) {
        if (!c.isStatic && body.stages[c.stage].alpha == wem::CombinerOp::Mod2x)
            body.stages[c.stage].alpha = wem::CombinerOp::Mod;
    }
}

/// Alpha is linear data, so the sample is a straight bilinear read of the
/// texture's own alpha channel, wrapped — the masks tile with their sheet.
f32 SampleAlphaWrapped(const tx::Texture& t, f32 u, f32 v) {
    const std::span<const u8> px = t.mipData(0);
    const i64 w = static_cast<i64>(t.width());
    const i64 h = static_cast<i64>(t.height());
    const auto wrapI = [](i64 i, i64 n) {
        i %= n;
        return static_cast<std::size_t>(i < 0 ? i + n : i);
    };
    const f32 fx = u * static_cast<f32>(w) - 0.5f;
    const f32 fy = v * static_cast<f32>(h) - 0.5f;
    const i64 x0 = static_cast<i64>(std::floor(fx));
    const i64 y0 = static_cast<i64>(std::floor(fy));
    const f32 dx = fx - static_cast<f32>(x0);
    const f32 dy = fy - static_cast<f32>(y0);
    const auto at = [&](i64 xi, i64 yi) {
        return static_cast<f32>(
                   px[(wrapI(yi, h) * static_cast<std::size_t>(w) + wrapI(xi, w)) * 4 + 3]) /
               255.0f;
    };
    return (at(x0, y0) * (1 - dx) + at(x0 + 1, y0) * dx) * (1 - dy) +
           (at(x0, y0 + 1) * (1 - dx) + at(x0 + 1, y0 + 1) * dx) * dy;
}

/// White RGB, the product of every mask's alpha times @p gain in alpha, at
/// the largest mask's size.
tx::Texture BakeAlphaProduct(const std::vector<tx::Texture>& maps, std::size_t w, std::size_t h,
                             f32 gain) {
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h);
    const std::span<u8> dst = out.mipData(0);
    for (std::size_t y = 0; y < h; ++y) {
        const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h);
        for (std::size_t x = 0; x < w; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(w);
            f32 a = 1.0f;
            for (const tx::Texture& map : maps)
                a *= SampleAlphaWrapped(map, u, v);
            a = std::clamp(a * gain, 0.0f, 1.0f);
            const std::size_t p = (y * w + x) * 4;
            dst[p + 0] = 255;
            dst[p + 1] = 255;
            dst[p + 2] = 255;
            dst[p + 3] = static_cast<u8>(a * 255.0f + 0.5f);
        }
    }
    return out;
}

/// Merge a Diablo III chain's STATIC alpha masks into one texture.
///
/// A `Legacy.fx` wing multiplies up to three mask alphas and closes on a
/// x2/x4 output gain ("the alpha gain is what makes a wing a wing" —
/// D3_MATERIAL_DESIGN.md §7); an M3 material has two alpha slots and no gain
/// anywhere. The static part of that product is a pure function of the
/// textures, so it bakes: one texture (white rgb, product alpha, the chain's
/// whole scalar gain folded in) carried by the first colour-inert static
/// stage; every other static contributor's alpha op becomes the identity, and
/// a DYNAMIC contributor — a scrolling sheet — keeps its own stage, with
/// Mod2x downgraded to Mod because its doubling now lives in the bake.
///
/// The exact gains come from the native block's combine codes (the wem
/// vocabulary collapsed x4 onto Mod2x at import, with a warning).
void BakeD3AlphaChains(wem::Document& document, io::IContentProvider* provider,
                       std::map<u32, BakedTexture>& baked, M3ExportReport& report) {
    if (provider == nullptr)
        return;

    // (static texture indices, gain in halves) → the baked document index —
    // a look's eight variant materials share one mask set and must share one
    // bake.
    std::map<std::pair<std::vector<u32>, int>, u32> made;

    for (wem::Model& model : document.models) {
        for (wem::ProfileMaterialSet& set : model.profileSets) {
            for (wem::Material& material : set.materials) {
                if (material.nativeKind() != wem::NativeKind::D3 ||
                    !material.NativeIsAuthoritative()) {
                    continue;
                }
                // `InitCommon`, not `MutableCommon`: the bake restates what the
                // native block says, and marking the block stale would blind
                // the exporter's own native readings (the `_pma` mode).
                wem::CommonMaterial& common = material.InitCommon();
                wem::CombinersBody* body = common.combiners();
                if (body == nullptr || body->stages.empty())
                    continue;
                const bool blendsAlpha = common.blend == wem::BlendMode::AlphaKey ||
                                         common.blend == wem::BlendMode::Transparent ||
                                         common.blend == wem::BlendMode::AlphaBlend ||
                                         common.blend == wem::BlendMode::AdditiveAlpha ||
                                         common.blend == wem::BlendMode::PremultipliedAlpha;
                if (!blendsAlpha)
                    continue;
                const auto* d3 = std::get_if<wem::native::D3Material>(&material.Native());
                if (d3 == nullptr || d3->opaquePasses.empty())
                    continue;
                const std::vector<u32> codes = AlphaCombineCodes(d3->opaquePasses.front());
                if (codes.size() != body->stages.size())
                    continue;
                const std::optional<AlphaChain> chain = PlanAlphaChain(codes, *body, common);
                // One static mask at unit gain is exactly an alpha slot, and
                // the lib plants it; a gain with no static carrier has nowhere
                // to bake.
                if (!chain || chain->statics.empty() ||
                    (chain->statics.size() < 2 && chain->gain <= 1.0f))
                    continue;

                std::pair<std::vector<u32>, int> foldKey;
                for (std::size_t s : chain->statics)
                    foldKey.first.push_back(body->stages[s].input.texture);
                foldKey.second = static_cast<int>(chain->gain * 2.0f);
                if (const auto hit = made.find(foldKey); hit != made.end()) {
                    RewriteAlphaChain(*body, *chain, hit->second);
                    continue;
                }

                std::vector<tx::Texture> maps;
                std::size_t w = 1, h = 1;
                for (std::size_t s : chain->statics) {
                    const u32 texture = body->stages[s].input.texture;
                    std::optional<tx::Texture> map =
                        texture < document.textures.size()
                            ? DecodeRgba8(*provider, document.textures[texture])
                            : std::nullopt;
                    if (!map) {
                        maps.clear();
                        break;
                    }
                    w = (std::max)(w, static_cast<std::size_t>(map->width()));
                    h = (std::max)(h, static_cast<std::size_t>(map->height()));
                    maps.push_back(std::move(*map));
                }
                if (maps.size() != chain->statics.size()) {
                    report.diagnostics.info(
                        wem::DiagCode::LossyKindConversion,
                        material.name + ": an alpha-chain mask could not decode; the two-slot "
                                        "crossing stands and the gain stays unexpressed");
                    continue;
                }

                const u32 first = body->stages[chain->statics.front()].input.texture;
                const u32 index =
                    AddBakedTexture(document, baked, BakeStem(document, first) + "_mask",
                                    BakeAlphaProduct(maps, w, h, chain->gain),
                                    // White RGB nothing reads; the product in alpha.
                                    {tx::TextureKind::Unused, tx::TextureKind::TransparencyMask});
                made.emplace(std::move(foldKey), index);
                RewriteAlphaChain(*body, *chain, index);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Clips
// ---------------------------------------------------------------------------

/// A Diablo III death collapses where its animation fires the collapse, which
/// the import keyed as the death rig's drop. Renamed Death, a clip that fires
/// none would drop the rig at its start by the name (the switch rule's *On
/// death*), so it is keyed not to.
void KeepDeathRigsUp(wem::Document& document, wem::Clip& clip) {
    if (clip.model >= document.models.size() || clip.containers.empty())
        return;
    wem::Model& model = document.models[clip.model];
    for (const wem::PhysicsRig& rig : model.physics.rigs) {
        if (rig.start != wem::RigStart::OnDeath)
            continue;
        const u32 channel = wem::PhysicsSwitchChannel(model, rig.id, wem::Channel::PhysicsRagdoll);
        if (wem::FindSubTrack(clip, channel) != nullptr)
            continue;
        wem::SubTrack track;
        track.channel = channel;
        track.interp = wem::Interpolation::Step;
        track.times.push_back(0.0f);
        const f32 up = 0.0f;
        const u8* bytes = reinterpret_cast<const u8*>(&up);
        track.values.assign(bytes, bytes + sizeof(f32));
        clip.containers.front().subTracks.push_back(std::move(track));
    }
}

/// Rename Diablo III and Diablo IV clips to the StarCraft II vocabulary.
///
/// The StarCraft II editor binds behaviour to the LEADING token of a sequence
/// name ('Stand 01', 'Attack 02'); a clip is renamed for what its actor plays
/// it for (`io::DiabloClipIntents`). One that says nothing keeps its own (it
/// stays selectable, just not auto-bound), and variants number per target in
/// encounter order.
void RestateDiabloSequenceNames(wem::Document& document, wem::Diagnostics& diagnostics) {
    if (!io::HasDiabloClips(document)) {
        return;
    }
    static constexpr const char* kTargets[] = {"",          "Stand", "Walk",  "Run",   "Attack",
                                               "Stand Hit", "Death", "Birth", "Spell", "Dead"};
    const std::vector<io::DiabloClipIntent> intents = io::DiabloClipIntents(document);
    std::map<std::string, int> counts;
    int renamed = 0;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (intents[c] == io::DiabloClipIntent::None)
            continue;
        wem::Clip& clip = document.clips[c];
        const std::string target = kTargets[static_cast<u32>(intents[c])];
        const int n = ++counts[target];
        clip.name = target + (n < 10 ? " 0" : " ") + std::to_string(n);
        if (intents[c] == io::DiabloClipIntent::Death)
            KeepDeathRigsUp(document, clip);
        ++renamed;
    }
    if (renamed != 0) {
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(renamed) +
                             " clip(s) renamed to the StarCraft II vocabulary by what their actor plays them for",
                         wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Sc2);
    }
}

/// Rename World of Warcraft clips to the StarCraft II vocabulary: Warcraft
/// III's names first, then the nomenclature a Warcraft III model takes.
void RestateM2SequenceNames(wem::Document& document, wem::Diagnostics& diagnostics) {
    if (document.defaultProfile != wem::ProfileId::Wow) {
        return;
    }
    diagnostics.append(::whiteout::models::cross::CrossM2Sequences(document).diagnostics);
    RenameSequencesForSc2(document, diagnostics);
}

/// Name World of Warcraft attachment points as StarCraft II's, on the WEM node
/// so the ATT_ and its bone agree.
void RestateM2AttachmentNames(wem::Document& document, wem::Diagnostics& diagnostics) {
    if (document.defaultProfile != wem::ProfileId::Wow) {
        return;
    }
    u32 matched = 0;
    u32 kept = 0;
    for (wem::Model& model : document.models) {
        for (wem::Node& node : model.nodes.nodes) {
            const wem::NativeBag::Entry* id = node.native.find("m2AttachmentId");
            if (node.kind != wem::NodeKind::Attachment || id == nullptr || id->value < 0 ||
                id->value > 0xFFFFFFFF) {
                continue;
            }
            const Wc3AttachmentName renamed = M2AttachmentNameToSc2(static_cast<u32>(id->value));
            node.name = renamed.name;
            ++(renamed.known ? matched : kept);
        }
    }
    if (matched != 0) {
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(matched) +
                             " attachment point(s) renamed through Warcraft III's "
                             "('HandRight' -> 'Ref_Hand Right')",
                         wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Sc2);
    }
    if (kept != 0) {
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(kept) +
                             " attachment point(s) Warcraft III has no name for are named from "
                             "World of Warcraft's words ('ShoulderRight' -> 'Ref_Shoulder Right')",
                         wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Sc2);
    }
}

/// Slower than a tile (or a turn) in ten minutes is a still image.
constexpr f32 kStillUvPeriodSeconds = 600.0f;
/// A rotation is keyed at eighth-turns: close enough for a linear quaternion
/// lerp to stay on the circle.
constexpr int kUvRotateKeysPerTurn = 8;

/// Give a constant-rate UV animation the keyed clip the M3 export can carry.
///
/// Diablo III states UV motion as a RATE (`UvAnimationFeature`), and only the
/// MDX exporter grew a consumer for that — the M3 side has none, so Imperius's
/// flames froze. The M3 spelling of "a loop the model runs on its own, off a
/// clock that is not the play's" is a SEQS `AlwaysGlobal` sequence, which WEM
/// writes as `AutoPlay | Persistent | WorldClocked` — and the container must be
/// CONCURRENT (`reference_m3_global_loops_and_subtracks`). One synthesized clip
/// per model carries linear `UvTranslate` keys over each rate's seamless
/// period (travel rounded to whole tiles, mdx_anim's argument: off by at most
/// half a tile per period against a visible snap at every wrap) and quaternion
/// `UvRotate` keys at eighth-turns; `convertUvTracks` and the layer wiring do
/// the rest, exactly as they do for a keyed source.
void SynthesizeUvRateClips(wem::Document& document) {
    constexpr f32 kTwoPi = 2.0f * std::numbers::pi_v<f32>;
    const auto pushF32 = [](std::vector<u8>& values, std::initializer_list<f32> parts) {
        for (const f32 part : parts) {
            const u8* bytes = reinterpret_cast<const u8*>(&part);
            values.insert(values.end(), bytes, bytes + sizeof(f32));
        }
    };
    for (std::size_t m = 0; m < document.models.size(); ++m) {
        wem::Model& model = document.models[m];
        std::vector<wem::SubTrack> tracks;
        f32 duration = 0.0f;
        for (wem::ProfileMaterialSet& set : model.profileSets) {
            const u32 look = set.defaultLook;
            for (std::size_t slot = 0; slot < set.slotBindings.size(); ++slot) {
                if (look >= set.slotBindings[slot].byLook.size())
                    continue;
                const u32 index = set.slotBindings[slot].byLook[look];
                if (index >= set.materials.size())
                    continue;
                const wem::CommonMaterial& common = set.materials[index].Common();
                for (const wem::MaterialFeature& feature : common.features) {
                    const wem::UvAnimationFeature* uv = feature.uvAnimation();
                    if (uv == nullptr || !uv->isConstantRate())
                        continue;
                    const auto makeChannel = [&](wem::Channel property,
                                                 wem::geom::AttrType type) -> wem::AnimChannel& {
                        wem::AnimChannel channel;
                        channel.id = model.animChannels.nextFreeId();
                        channel.target.kind = wem::TrackTarget::Kind::MaterialFeature;
                        channel.target.material.profile = set.profile;
                        channel.target.material.slot = static_cast<u32>(slot);
                        channel.target.material.look = look;
                        channel.target.sub = feature.id;
                        channel.target.channel = property;
                        channel.valueType = type;
                        model.animChannels.channels.push_back(std::move(channel));
                        return model.animChannels.channels.back();
                    };
                    if (uv->scrollRate.x != 0.0f || uv->scrollRate.y != 0.0f) {
                        f32 period = 0.0f;
                        for (const f32 axis : {uv->scrollRate.x, uv->scrollRate.y}) {
                            if (axis != 0.0f)
                                period = (std::max)(period, 1.0f / std::abs(axis));
                        }
                        if (period <= 0.0f || period > kStillUvPeriodSeconds)
                            continue;
                        wem::AnimChannel& channel =
                            makeChannel(wem::Channel::UvTranslate, wem::geom::AttrType::F32x3);
                        channel.initValue.assign(sizeof(f32) * 3, 0);
                        wem::SubTrack track;
                        track.channel = channel.id;
                        track.interp = wem::Interpolation::Linear;
                        track.times = {0.0f, period};
                        pushF32(track.values, {0.0f, 0.0f, 0.0f});
                        pushF32(track.values, {std::round(uv->scrollRate.x * period),
                                               std::round(uv->scrollRate.y * period), 0.0f});
                        tracks.push_back(std::move(track));
                        duration = (std::max)(duration, period);
                    }
                    if (uv->rotateRate != 0.0f) {
                        const f32 period = kTwoPi / std::abs(uv->rotateRate);
                        if (period > kStillUvPeriodSeconds)
                            continue;
                        wem::AnimChannel& channel =
                            makeChannel(wem::Channel::UvRotate, wem::geom::AttrType::Quat);
                        channel.initValue.clear();
                        pushF32(channel.initValue, {0.0f, 0.0f, 0.0f, 1.0f});
                        wem::SubTrack track;
                        track.channel = channel.id;
                        track.interp = wem::Interpolation::Linear;
                        const f32 sign = uv->rotateRate < 0.0f ? -1.0f : 1.0f;
                        for (int k = 0; k <= kUvRotateKeysPerTurn; ++k) {
                            const f32 theta = sign * kTwoPi * static_cast<f32>(k) /
                                              static_cast<f32>(kUvRotateKeysPerTurn);
                            track.times.push_back(period * static_cast<f32>(k) /
                                                  static_cast<f32>(kUvRotateKeysPerTurn));
                            pushF32(track.values, {0.0f, 0.0f, std::sin(theta * 0.5f),
                                                   std::cos(theta * 0.5f)});
                        }
                        tracks.push_back(std::move(track));
                        duration = (std::max)(duration, period);
                    }
                }
            }
        }
        if (tracks.empty())
            continue;
        wem::Clip clip;
        clip.name = "uv scroll";
        clip.model = static_cast<u32>(m);
        clip.duration = duration;
        clip.looping = true;
        clip.flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::Persistent |
                     wem::ClipFlags::WorldClocked;
        // Each track ends at its own period and loops there, which is
        // StarCraft II's reading; under Warcraft III's every track would hold
        // its last key until the longest period ended, and the restatement
        // to M3 would write that hold in.
        clip.readRule = wem::ReadRule::Sc2;
        wem::SubTrackContainer container;
        container.name = clip.name;
        container.concurrent = true;
        container.subTracks = std::move(tracks);
        clip.containers.push_back(std::move(container));
        document.clips.push_back(std::move(clip));
    }
}

// ---------------------------------------------------------------------------
// Textures
// ---------------------------------------------------------------------------

/// One planned texture write: which document texture, what it was called at
/// the source, and where it lands relative to the model.
struct TexturePlan {
    std::size_t index = 0;
    std::string sourceKey; ///< The path or `#<id>` the provider resolves.
    std::string outName;   ///< The relative name the model now carries.
};

/// Name every file-backed texture's output and repoint the DOCUMENT at it.
///
/// Before the conversion, not after: an `.m3` has no texture table — `toM3`
/// builds its path map from `document.textures` in order and stamps each
/// layer's own path string — so the document is the one place a rename
/// reaches every reader.
///
/// The name is the source's own basename (what a StarCraft II path would say
/// under `Assets/Textures/`), disambiguated by index on collision, and the
/// model's stem for a texture the source only had an id for. A file Warcraft
/// III ships is named by its tier and path instead (`ExportTextureStem`), and
/// so is the video of one, whose stem is its still's. Replaceables
/// (`replaceableId != 0`) name a runtime team colour or glow that no file
/// backs, in either game; they are left alone for the surface pass to spend.
/// A texture @p inGame says the target game ships keeps its path and is not
/// written: the game has it.
std::vector<TexturePlan> PlanTextures(wem::Document& document, const std::string& modelStem,
                                      io::IContentProvider* provider,
                                      const std::map<u32, SequenceVideo>& videos,
                                      const std::function<bool(const std::string&)>& inGame,
                                      TextureExportCounters& counters) {
    std::vector<TexturePlan> plans;
    std::map<std::string, std::size_t> taken;
    // Read before the loop renames them: a video's still may come first.
    std::vector<std::string> sources;
    for (const wem::TextureRef& ref : document.textures)
        sources.push_back(ref.path);
    for (std::size_t i = 0; i < document.textures.size(); ++i) {
        wem::TextureRef& ref = document.textures[i];
        // A replaceable that RESOLVED is exportable: the WC3 driver hands the
        // team glow its game file as a path, and a WoW creature skin arrives
        // as the fileDataID the display record baked (`BakeM2Replaceables`).
        // Only a slot still keyed on nothing stays a runtime slot — skipping
        // every pathless replaceable left the Earth Spirit's type-11 body
        // layers with empty paths and the whole model black.
        if (ref.replaceableId != 0 && ref.path.empty() &&
            wem::KeyKind(ref.key) == wem::TextureKeyKind::None)
            continue;

        std::string key = ref.path.empty() ? TextureIdKey(ref) : ref.path;
        if (key.empty())
            continue;
        if (inGame && key[0] != '#' && inGame(key)) {
            ++counters.inGame;
            continue;
        }

        std::string base;
        if (const auto video = videos.find(static_cast<u32>(i));
            video != videos.end() && video->second.still < sources.size()) {
            // `<still>` or `<still>_<n>` (UniqueVideoPath): the still's stem
            // and the number.
            const std::string still = ExportTextureStem(nullptr, sources[video->second.still]);
            const std::string own = ExportTextureStem(nullptr, key);
            base = ExportTextureStem(provider, sources[video->second.still]) +
                   (export_text::Lower(own).starts_with(export_text::Lower(still)) ? own.substr(still.size())
                                                                                     : std::string());
        } else if (key[0] != '#') {
            base = ExportTextureStem(provider, key);
        }
        if (base.empty())
            base = modelStem + "_" + std::to_string(i);

        // A texture sequence's video stays one (sequence_video.h).
        const char* extension = export_text::Lower(key).ends_with(".ogv") ? ".ogv" : ".dds";
        std::string name = kTextureDir + base + extension;
        const auto [it, fresh] = taken.emplace(export_text::Lower(name), i);
        if (!fresh)
            name = kTextureDir + base + "_" + std::to_string(i) + extension;

        ref.path = name;
        ref.key = wem::TexturePath{name};
        plans.push_back({i, std::move(key), std::move(name)});
    }
    return plans;
}

/// Read and decode the texture @p sourceKey names, saying why when it cannot.
std::optional<tx::Texture> DecodeSource(io::IContentProvider* provider,
                                        const std::string& sourceKey, wem::Diagnostics& out) {
    if (provider == nullptr)
        return std::nullopt;
    const std::optional<TextureFile> file = ReadTextureFile(*provider, ContentRefForKey(sourceKey));
    if (!file) {
        out.warn(wem::DiagCode::TextureUnresolved, "texture '" + sourceKey + "' is not readable");
        return std::nullopt;
    }
    TextureDecode decoded = DecodeTexture(file->bytes, file->extension);
    if (!decoded.texture) {
        out.warn(wem::DiagCode::TextureUnresolved,
                 "texture '" + sourceKey + "' did not decode: " + decoded.problem);
    }
    return std::move(decoded.texture);
}

/// The War3 (Mod) copies, read out of a StarCraft II install on demand.
class War3ModCopies {
public:
    /// The copies, or why there are none.
    struct Opened {
        std::unique_ptr<War3ModCopies> copies;
        std::string error;
    };

    static Opened Open(const std::string& install) {
        if (install.empty())
            return {nullptr, "no StarCraft II install was found"};
#if WHITEOUT_HAS_CASC
        std::string error;
        std::unique_ptr<io::IStorageSource> storage = io::CascSource::Open(install, {}, error);
        if (!storage)
            return {nullptr, std::move(error)};
        return {std::make_unique<War3ModCopies>(std::move(storage)), {}};
#else
        return {nullptr, "this build reads no CASC storage"};
#endif
    }

    explicit War3ModCopies(std::unique_ptr<io::IStorageSource> storage)
        : storage_(std::move(storage)) {}

    /// The decoded copy named @p name, or nothing when the mod ships none.
    std::optional<tx::Texture> Read(const std::string& name) const {
        io::SourceRead read;
        if (!storage_->Read(kWar3ModTextureDir + export_text::Lower(name), Wc3ArtTier::Classic, read) ||
            read.data.empty())
            return std::nullopt;
        return DecodeTexture(read.data, ".dds").texture;
    }

private:
    std::unique_ptr<io::IStorageSource> storage_;
};

/// Everything @p bake hands the encoder, as one number.
u64 BakeDigest(const BakedTexture& bake) {
    const tx::Texture& t = bake.texture;
    u64 h = 0xCBF29CE484222325ull;
    const auto mix = [&h](u64 v) {
        h = (h ^ v) * 0x100000001B3ull;
        h ^= h >> 32;
    };
    for (const u64 v : {u64{t.width()}, u64{t.height()}, u64{t.depth()}, u64{t.arraySize()}, u64{t.mipCount()},
                        static_cast<u64>(t.format()), static_cast<u64>(t.type()), static_cast<u64>(t.kind()),
                        static_cast<u64>(t.isSrgb()), static_cast<u64>(bake.format), static_cast<u64>(bake.mips)})
        mix(v);
    for (u32 c = 0; c < 4; ++c)
        mix(static_cast<u64>(t.channelKind(static_cast<tx::Channel>(c))));
    const auto mixBytes = [&mix](std::span<const u8> bytes) {
        std::size_t i = 0;
        for (; i + sizeof(u64) <= bytes.size(); i += sizeof(u64)) {
            u64 word;
            std::memcpy(&word, bytes.data() + i, sizeof(u64));
            mix(word);
        }
        for (; i < bytes.size(); ++i)
            mix(bytes[i]);
    };
    mixBytes(t.data());
    // The blocks it may keep are part of what is written.
    if (bake.blocksFrom != nullptr) {
        mix(static_cast<u64>(bake.blocksFrom->format()));
        mixBytes(bake.blocksFrom->data());
    }
    return h;
}

/// Write every planned texture the written @p model reads under @p assetRoot,
/// converted to `.dds` -- or, given @p war3, name War3 (Mod)'s own copy where
/// it ships the same picture. A bake @p bakedWritten holds alike is not made
/// again.
void ExportTextures(const M3ExportRequest& request, const fs::path& assetRoot,
                    const std::vector<TexturePlan>& plans,
                    const std::map<u32, BakedTexture>& baked, const std::map<u32, SequenceVideo>& videos,
                    const War3ModCopies* war3, ::whiteout::m3::Model& model,
                    std::map<fs::path, u64>& bakedWritten, M3ExportReport& report) {
    io::IContentProvider* provider = request.subject.provider;
    TextureExportCounters& counters = report.textures;
    // Asked of the written model rather than the plan, which names every
    // document texture: a Reforged source's diffuse, normal and ORM are what
    // the bake turned into StarCraft II maps, and nothing reads them after.
    const std::unordered_set<std::string> named = M3TexturePathsNamed(model);
    const io::ExportProgress& progress = io::ProgressOr(request.subject.progress);
    progress.Begin(io::ExportStage::WritingTextures, static_cast<u32>(plans.size()));
    u32 step = 0;
    for (const TexturePlan& plan : plans) {
        progress.Step(step++);
        if (!named.contains(TexturePathKey(plan.outName))) {
            ++counters.unused;
            continue;
        }
        const fs::path outFile = assetRoot / io::FsPathFromUtf8(plan.outName);

        // A texture sequence's video was made a moment ago, as a bake was.
        if (const auto video = videos.find(static_cast<u32>(plan.index)); video != videos.end()) {
            if (!WriteFileCreatingDirs(outFile, video->second.bytes)) {
                report.diagnostics.warn(wem::DiagCode::Unspecified,
                                        "could not write '" + io::PathToUtf8(outFile) + "'");
                ++counters.failed;
                continue;
            }
            ++counters.exported;
            continue;
        }

        // A baked map has no file behind it — it was made out of the source's
        // own maps a moment ago — so it goes straight to the encoder, and over
        // any file already there: that file is an earlier export's bake, and
        // keeping it hid every fix to the bake (the footman's plume kept its
        // old cutout in the map).
        if (const auto wasBaked = baked.find(static_cast<u32>(plan.index));
            wasBaked != baked.end()) {
            const u64 digest = BakeDigest(wasBaked->second);
            if (const auto written = bakedWritten.find(outFile);
                written != bakedWritten.end() && written->second == digest) {
                ++counters.skipped;
                continue;
            }
            const EncodedTexture made = EncodeBaked(wasBaked->second);
            if (!made.note.empty()) {
                report.diagnostics.warn(wem::DiagCode::Unspecified,
                                        "the baked texture '" + plan.outName + "' " + made.note);
            }
            if (!made) {
                report.diagnostics.warn(wem::DiagCode::Unspecified,
                                        "the baked texture '" + plan.outName +
                                            "' did not encode: " + made.problem);
                ++counters.failed;
                continue;
            }
            if (!WriteFileCreatingDirs(outFile, made.bytes)) {
                report.diagnostics.warn(wem::DiagCode::Unspecified,
                                        "could not write '" + io::PathToUtf8(outFile) + "'");
                ++counters.failed;
                continue;
            }
            bakedWritten.insert_or_assign(outFile, digest);
            ++counters.exported;
            continue;
        }

        // Before a file already there is kept: the mod's copy is the point of
        // asking, and that file is only an earlier export's.
        std::optional<tx::Texture> decoded;
        bool decodeTried = false;
        if (war3 != nullptr && plan.sourceKey[0] != '#') {
            const std::string name = War3ModTextureName(plan.sourceKey);
            std::optional<tx::Texture> shipped = name.empty() ? std::nullopt : war3->Read(name);
            if (shipped) {
                decoded = DecodeSource(provider, plan.sourceKey, report.diagnostics);
                decodeTried = true;
                if (decoded && SameTexturePicture(*decoded, *shipped)) {
                    RenameM3TexturePath(model, plan.outName, kTextureDir + name);
                    ++counters.inWar3Mod;
                    continue;
                }
            }
        }

        std::error_code ec;
        if (fs::exists(outFile, ec)) {
            ++counters.skipped;
            continue;
        }
        if (!decodeTried)
            decoded = DecodeSource(provider, plan.sourceKey, report.diagnostics);
        if (!decoded) {
            ++counters.failed;
            continue;
        }
        const EncodedTexture encoded = EncodeGameDds(*decoded);
        if (!encoded) {
            report.diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                    "texture '" + plan.sourceKey +
                                        "' did not convert to .dds: " + encoded.problem);
            ++counters.failed;
            continue;
        }
        if (!WriteFileCreatingDirs(outFile, encoded.bytes)) {
            report.diagnostics.warn(wem::DiagCode::Unspecified,
                                    "could not write '" + io::PathToUtf8(outFile) + "'");
            ++counters.failed;
            continue;
        }
        ++counters.exported;
    }
}

// ---------------------------------------------------------------------------
// Warcraft III extras
// ---------------------------------------------------------------------------

/// Warcraft III's team glow as a mask: the glow's shape is on its red over a
/// flat alpha, which an emissive slot would read gamma-decoded, so a texture
/// with that red moved into alpha carries the shape to the team op
/// (`wc3_sc2_emitters.cpp`, row 22). Only when an emitter draws the glow; the
/// mask's document index, or `kInvalidIndex`.
u32 AddTeamGlowMask(wem::Document& document, std::map<u32, BakedTexture>& baked) {
    if (document.models.empty())
        return wem::kInvalidIndex;
    const auto& nodes = document.models.front().nodes.nodes;
    const bool drawsGlow = std::any_of(nodes.begin(), nodes.end(), [](const wem::Node& node) {
        const auto* pe = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload);
        return pe != nullptr && pe->replaceableId == kReplaceableTeamGlow;
    });
    std::optional<tx::Texture> glow = drawsGlow ? WhiteTeamGlow() : std::nullopt;
    if (!glow)
        return wem::kInvalidIndex;
    const std::span<u8> px = glow->mipData(0);
    for (usize i = 0; i + 3 < px.size(); i += 4) {
        px[i + 3] = px[i];
        px[i + 0] = 255;
        px[i + 1] = 255;
        px[i + 2] = 255;
    }
    return AddBakedTexture(document, baked, kTeamGlowMaskPath, std::move(*glow),
                           {tx::TextureKind::Unused, tx::TextureKind::AlphaMask});
}

/// The targeting volume's size is its bone's scale, a rest no retarget keeps,
/// so it is stated here on the bone `toM3` made for the node -- the IREF
/// inverting position and scale, as Blizzard's 1,149 volumes do -- and the
/// ATVL is a unit sphere's half on it.
void StateTargetVolume(const Wc3ToSc2Result& restated, const io::M3ExportResult& converted,
                       ::whiteout::m3::Model& model) {
    constexpr f32 kUnitSphereHalf = 0.5f;
    if (restated.volTargetNode >= converted.map.nodeBone.size())
        return;
    const u32 bone = converted.map.nodeBone[restated.volTargetNode];
    if (bone >= model.bones.size() || bone >= model.initialReference.size())
        return;
    ::whiteout::m3::Bone& target = model.bones[bone];
    target.scale.initValue = restated.volTargetScale;
    Matrix44f bind = Matrix44f::identity();
    bind.data[0][0] = restated.volTargetScale.x;
    bind.data[1][1] = restated.volTargetScale.y;
    bind.data[2][2] = restated.volTargetScale.z;
    bind.data[3][0] = target.position.initValue.x;
    bind.data[3][1] = target.position.initValue.y;
    bind.data[3][2] = target.position.initValue.z;
    model.initialReference[bone].matrix = Matrix44f::inverse(bind);
    ::whiteout::m3::AttachmentVolume volume;
    volume.bone1 = bone;
    volume.bone2 = bone;
    volume.boneIndex = static_cast<u16>(bone);
    volume.shapeType = ::whiteout::m3::HitTestShapeType::Sphere;
    volume.sizeX = kUnitSphereHalf;
    model.attachmentVolumes.push_back(std::move(volume));
    model.attachmentVolumesAddon0.push_back(0);
    model.attachmentVolumesAddon1.push_back(0);
}

/// The models a Warcraft III document names beside itself: the ones its
/// model-spawning emitters spawn, and the ones its attachment points carry.
struct ChildModelPaths {
    std::vector<std::string> spawned;
    std::vector<std::string> attached;
    /// Of the points a StarCraft set carries the model of already
    /// (`kSc2ChildWritten`), the ones its model particles draw from a file.
    std::vector<std::string> particleFiles;
};

ChildModelPaths ChildModelsOf(const wem::Document& document) {
    ChildModelPaths paths;
    if (document.models.empty())
        return paths;
    for (const wem::Node& node : document.models.front().nodes.nodes) {
        if (node.removed)
            continue;
        if (const auto* pe = std::get_if<wem::Wc3ParticleEmitter1Payload>(&node.payload);
            pe != nullptr && !pe->spawnModel.path.empty())
            paths.spawned.push_back(pe->spawnModel.path);
        if (const auto* at = std::get_if<wem::AttachmentPayload>(&node.payload);
            at != nullptr && node.kind == wem::NodeKind::Attachment && !at->asset.path.empty()) {
            const i64 written = node.native.value(kSc2ChildWritten);
            if (written == 0)
                paths.attached.push_back(at->asset.path);
            else if (written == kChildParticle)
                paths.particleFiles.push_back(at->asset.path);
        }
    }
    return paths;
}

/// The child model @p source names, parsed; nothing, said in @p report, where
/// it is not found or does not parse.
std::optional<::whiteout::mdx::Model> ReadChildModel(io::IContentProvider& provider, const std::string& source,
                                                     const char* kind, M3ExportReport& report) {
    std::string actualExt;
    std::optional<std::vector<u8>> bytes = provider.ReadFile(source, &actualExt);
    if (!bytes || bytes->empty()) {
        report.diagnostics.warn(wem::DiagCode::AssetUnresolved,
                                std::string(kind) + " model '" + source + "' was not found",
                                wem::ElementRef());
        return std::nullopt;
    }
    const std::string ext = export_text::Lower(
        actualExt.empty() ? fs::path(export_text::ForwardSlashes(source)).extension().string() : actualExt);
    try {
        ::whiteout::mdx::Parser parser;
        return parser.parse(std::span<const u8>(bytes->data(), bytes->size()),
                            ext == ".mdl" ? ::whiteout::mdx::MDLXFormat::MDL
                                          : ::whiteout::mdx::MDLXFormat::MDX);
    } catch (const std::exception& e) {
        report.diagnostics.warn(wem::DiagCode::AssetUnresolved,
                                std::string(kind) + " model '" + source + "' did not parse: " + e.what(),
                                wem::ElementRef());
        return std::nullopt;
    }
}

/// Warcraft III's child models -- what its model-spawning emitters spawn and
/// its attachment points carry -- name `.mdl` files, which the viewer resolves
/// like any model. Each is exported once as a `.m3` of its own under the
/// chain's asset root, sharing its textures folder, and the model particle
/// names it by that path (WC3_TO_SC2_COMPLETION_PLAN.md C8.1). Keyed by the
/// path as the document names it; a model not written is absent. A check
/// writes nothing and names each where it would go.
std::map<std::string, std::string> ExportChildModels(const std::vector<std::string>& sources,
                                                     const char* kind,
                                                     const M3ExportRequest& request,
                                                     M3ExportChain& chain, int depth,
                                                     M3ExportReport& report) {
    io::IContentProvider* provider = request.subject.provider;
    std::map<std::string, std::string> paths;
    if (sources.empty() || provider == nullptr)
        return paths;
    if (depth >= kMaxSpawnDepth) {
        report.diagnostics.warn(wem::DiagCode::FeatureDropped,
                                std::string("a child model names ") + kind + " models of its own " +
                                    std::to_string(kMaxSpawnDepth) +
                                    " levels down; they were not written",
                                wem::ElementRef());
        return paths;
    }
    std::map<std::string, std::string>& written = chain.spawnedModels;
    for (const std::string& source : sources) {
        const std::string key = export_text::ForwardSlashes(export_text::Lower(source));
        if (const auto done = written.find(key); done != written.end()) {
            if (!done->second.empty())
                paths[source] = done->second;
            continue;
        }
        written[key] = std::string();

        // Named by the file's stem, once: a second file with the same stem
        // takes a number (the names meet on a case-blind file system).
        const std::string stem =
            io::PathToUtf8(io::FsPathFromUtf8(export_text::ForwardSlashes(source)).stem());
        std::string modelPath = kSpawnedModelDir + stem + ".m3";
        for (int n = 1; std::any_of(written.begin(), written.end(),
                                    [&](const auto& entry) {
                                        return export_text::Lower(entry.second) ==
                                               export_text::Lower(modelPath);
                                    });
             ++n)
            modelPath = kSpawnedModelDir + stem + "_" + std::to_string(n) + ".m3";
        if (request.checkOnly) {
            written[key] = modelPath;
            paths[source] = modelPath;
            continue;
        }

        std::optional<::whiteout::mdx::Model> model = ReadChildModel(*provider, source, kind, report);
        if (!model)
            continue;
        io::MdxModelAdapter adapter(std::move(*model), {}, provider);
        adapter.SetModelPath(source);
        M3ExportRequest child;
        child.subject = {&adapter, provider, chain.assetRoot / io::FsPathFromUtf8(modelPath), stem};
        child.subject.replaceables = request.subject.replaceables;
        child.options = request.options;
        // A model an actor places stands alone: what it carries goes in it.
        if (child.options.childModels == ChildModels::Separate)
            child.options.childModels = ChildModels::Inline;
        child.starCraft2Install = request.starCraft2Install;
        const M3ExportReport made = ExportInChain(child, chain, depth + 1);
        if (!made.ok) {
            report.diagnostics.warn(wem::DiagCode::AssetUnresolved,
                                    std::string(kind) + " model '" + source + "' was not written: " + made.error,
                                    wem::ElementRef());
            continue;
        }
        report.diagnostics.info(wem::DiagCode::LossyKindConversion,
                                std::string(kind) + " model '" + source + "' written as " + modelPath + " (" +
                                    std::to_string(made.diagnostics.size()) +
                                    " diagnostic(s) of its own)",
                                wem::ElementRef());
        written[key] = modelPath;
        paths[source] = modelPath;
        report.spawnedModels += 1 + made.spawnedModels;
        report.textures += made.textures;
    }
    return paths;
}

/// A ground splat as its table's row states it: its texture, its half extent,
/// a colour at each of three points and the times between them -- a splat's
/// lifespan and decay, an ubersplat's birth, pause and decay.
struct GroundSplat {
    std::string texture;
    f32 scale = 1.0f;
    std::array<std::array<f32, 4>, 3> colors{};
    f32 attack = 0.0f, hold = 0.0f, decay = 0.0f;
    u32 columns = 1, rows = 1;
    std::array<u32, 3> life{0, 0, 1}, dying{0, 0, 1};
    i32 blend = 0;

    f32 total() const {
        return attack + hold + decay;
    }
};

std::optional<GroundSplat> GroundSplatOf(wem::EventCategory category, const std::string& code) {
    GroundSplat s;
    const auto interval = [](i32 start, i32 end, i32 repeat) {
        return std::array<u32, 3>{static_cast<u32>(std::max(start, 0)), static_cast<u32>(std::max(end, 0)),
                                  static_cast<u32>(std::max(repeat, 1))};
    };
    if (category == wem::EventCategory::Splat || category == wem::EventCategory::Footprint) {
        const io::SplEntry* row = io::FindSpl(code);
        if (row == nullptr)
            return std::nullopt;
        s.texture = row->file;
        s.scale = row->scale;
        for (int k = 0; k < 4; ++k) {
            s.colors[0][k] = row->startC[k];
            s.colors[1][k] = row->midC[k];
            s.colors[2][k] = row->endC[k];
        }
        s.attack = row->lifespan;
        s.decay = row->decay;
        s.columns = static_cast<u32>(std::max(row->columns, 1));
        s.rows = static_cast<u32>(std::max(row->rows, 1));
        s.life = interval(row->uvLifeStart, row->uvLifeEnd, row->lifespanRepeat);
        s.dying = interval(row->uvDecayStart, row->uvDecayEnd, row->decayRepeat);
        s.blend = row->blendMode;
    } else if (category == wem::EventCategory::UberSplat) {
        const io::UbrEntry* row = io::FindUbr(code);
        if (row == nullptr)
            return std::nullopt;
        s.texture = row->file;
        s.scale = row->scale;
        for (int c = 0; c < 3; ++c)
            for (int k = 0; k < 4; ++k)
                s.colors[c][k] = row->c[c][k];
        s.attack = row->birthTime;
        s.hold = row->pauseTime;
        s.decay = row->decay;
        s.blend = row->blendMode;
    } else {
        return std::nullopt;
    }
    if (s.texture.empty() || !(s.total() > 0.0f))
        return std::nullopt;
    return s;
}

/// Warcraft III lays a splat on the ground under its event, the model's
/// ground: a particle floats this far over it, out of the ground's depth.
constexpr f32 kSplatLift = 4.0f;
/// A projector's box reaches this far past the event's node and the ground.
constexpr f32 kSplatReach = 64.0f;
u32 Milliseconds(f32 seconds) {
    return static_cast<u32>(std::lround(std::max(seconds, 0.0f) * 1000.0f));
}

/// The model a splat is, as Warcraft III would hold it, its `Birth` the
/// splat's life from where it fires: a squirt of one flat particle (marked
/// `kWc3GroundSplat` once imported, so it crosses lying on the ground), or,
/// for a projector, a material over @p texture and a helper the projector
/// takes the place of. @p height is the event's above the model's ground.
::whiteout::mdx::Model SplatModel(const GroundSplat& s, bool projector, f32 height, const std::string& name,
                                  const std::string& texture) {
    namespace mdx = ::whiteout::mdx;
    mdx::Model m;
    m.version = 800;
    m.modelName = name;
    mdx::Sequence birth;
    birth.name = "Birth";
    birth.intervalEnd = std::max(Milliseconds(s.total()), 1u);
    birth.flags = mdx::Sequence::Flag::NonLooping;
    m.sequences.push_back(birth);
    mdx::Texture sheet;
    sheet.fileName = texture;
    m.textures.push_back(sheet);
    mdx::Node node;
    node.name = name;
    if (projector) {
        // A splat's blend modes are the particle filters (`SplatBlendModeToFilter`).
        static constexpr mdx::Layer::FilterMode kFilters[] = {
            mdx::Layer::FilterMode::Blend, mdx::Layer::FilterMode::Additive, mdx::Layer::FilterMode::Modulate,
            mdx::Layer::FilterMode::Modulate2x, mdx::Layer::FilterMode::Transparent};
        mdx::Layer layer;
        layer.filterMode = kFilters[std::clamp(s.blend, 0, 4)];
        layer.shadingFlags = mdx::Layer::ShadingFlag::Unshaded | mdx::Layer::ShadingFlag::Unfogged;
        layer.textureAnimationId = 0xFFFFFFFFu;
        mdx::Material material;
        material.layers.push_back(layer);
        m.materials.push_back(material);
        node.type = mdx::Node::NodeType::Helper;
        m.helpers.push_back(mdx::Helper{node});
        m.pivotPoints.push_back(Vector3f{0.0f, 0.0f, 0.0f});
        return m;
    }
    node.type = mdx::Node::NodeType::ParticleEmitter2;
    node.flags = mdx::Node::NodeFlag::ParticleEmitter | mdx::Node::NodeFlag::Unshaded |
                 mdx::Node::NodeFlag::Unfogged | mdx::Node::NodeFlag::XYQuad;
    mdx::ParticleEmitter2 pe;
    pe.node = node;
    pe.lifespan = s.total();
    pe.filterMode = static_cast<u32>(std::clamp(s.blend, 0, 4));
    pe.rows = s.rows;
    pe.columns = s.columns;
    // The middle colour where the splat's lifespan ends; an ubersplat's pause
    // holds it, which three colours cannot, so it fades across the pause.
    pe.time = std::clamp((s.attack + s.hold) / s.total(), 0.0f, 1.0f);
    for (int k = 0; k < 3; ++k) {
        pe.segmentColor[k] = Vector3f{s.colors[k][0], s.colors[k][1], s.colors[k][2]};
        pe.segmentAlpha[k] = static_cast<u8>(std::clamp(std::lround(s.colors[k][3] * 255.0f), 0L, 255L));
        pe.segmentScaling[k] = s.scale;
    }
    pe.headInterval = s.life;
    pe.headDecayInterval = s.dying;
    pe.tailInterval = {0, 0, 1};
    pe.tailDecayInterval = {0, 0, 1};
    pe.squirt = 1;
    // One burst where the clip starts: a step up to one and back down.
    auto& rate = pe.emissionRateTracks;
    rate.isUsed = true;
    rate.interpolationType = mdx::InterpolationType::None;
    rate.timestamps = {0u, std::clamp(birth.intervalEnd / 2u, 1u, 33u)};
    rate.keys_data = {1.0f, 0.0f};
    rate.keyCount = 2;
    m.particleEmitters2.push_back(std::move(pe));
    m.pivotPoints.push_back(Vector3f{0.0f, 0.0f, kSplatLift - height});
    return m;
}

/// A projector's texture: the splat's cell of its sheet, tinted by its middle
/// colour, since a projector has no flipbook and no colour of its own. A
/// splat that flips holds the cell it shows longest: where its decay starts,
/// or where its lifespan ends when that is the longer. Turned half round:
/// Warcraft III puts the cell's top left at the model's +X +Y corner
/// (`CSplatEmitter::RenderSplat`), a projector at its -X -Y (`XLeft`, `YBack`).
std::optional<tx::Texture> SplatCell(io::IContentProvider& provider, const GroundSplat& s) {
    wem::TextureRef ref;
    ref.path = s.texture;
    ref.key = wem::TexturePath{s.texture};
    std::optional<tx::Texture> sheet = DecodeRgba8(provider, ref);
    if (!sheet || sheet->width() < s.columns || sheet->height() < s.rows)
        return std::nullopt;
    const u32 width = sheet->width() / s.columns, height = sheet->height() / s.rows;
    const u32 cell = std::min(s.decay >= s.attack ? s.dying[0] : s.life[1], s.columns * s.rows - 1);
    const u32 left = (cell % s.columns) * width, top = (cell / s.columns) * height;
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height);
    const std::span<const u8> from = sheet->mipData(0);
    const std::span<u8> to = out.mipData(0);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            const std::size_t a = (static_cast<std::size_t>(top + y) * sheet->width() + left + x) * 4;
            const std::size_t b = (static_cast<std::size_t>(height - 1 - y) * width + (width - 1 - x)) * 4;
            for (int c = 0; c < 3; ++c)
                to[b + c] = static_cast<u8>(std::clamp(std::lround(from[a + c] * s.colors[1][c]), 0L, 255L));
            to[b + 3] = from[a + 3];
        }
    }
    return out;
}

/// @p made's materials and sections under @p host's profiles, the set of the
/// same profile where it has one and its first otherwise, so a placement takes
/// its look whichever Warcraft III shading the host is drawn with.
void TakeHostProfiles(wem::Document& made, const wem::Document& host) {
    if (made.models.empty() || host.models.empty() || made.profiles == host.profiles)
        return;
    const wem::ProfileMask mask = host.declaredMask();
    for (wem::Model& model : made.models) {
        std::vector<wem::ProfileMaterialSet> sets;
        for (const wem::ProfileMaterialSet& theirs : host.models.front().profileSets) {
            const wem::ProfileMaterialSet* own = model.setFor(theirs.profile);
            if (own == nullptr && !model.profileSets.empty())
                own = &model.profileSets.front();
            if (own == nullptr)
                continue;
            sets.push_back(*own);
            sets.back().profile = theirs.profile;
        }
        model.profileSets = std::move(sets);
        for (wem::Mesh& mesh : model.meshes)
            for (wem::MeshSection& section : mesh.sections)
                section.profiles = section.profiles == wem::kNoProfiles ? section.profiles : mask;
    }
    made.profiles = host.profiles;
    made.defaultProfile = host.defaultProfile;
    made.assetProfile = host.assetProfile;
}

/// A splat model's helper made the projector a splat is: an orthographic box
/// the splat's size, from over the node down past the ground, fading in, holding
/// and fading out as the row says, and left where it was cast.
void MakeSplatProjector(wem::Document& made, const GroundSplat& s, f32 height) {
    wem::Node& node = made.models.front().nodes.nodes.front();
    node.kind = wem::NodeKind::Projector;
    node.resetPayloadForKind();
    auto& payload = std::get<wem::ProjectorPayload>(node.payload);
    payload.materialSlot = 0;
    wem::native::M3Projector& r = payload.record;
    r.sourceVersion = 5;
    r.projectionType = wem::native::M3ProjectionType::Orthographic;
    // Every shipped null is 0; the writer keeps a box edge off its own.
    const auto rest = [](auto& ref, auto value) {
        ref.initValue = value;
        ref.nullValue = {};
        ref.unused = -1;
    };
    rest(r.boxOffsetXLeft, -s.scale);
    rest(r.boxOffsetXRight, s.scale);
    rest(r.boxOffsetYFront, -s.scale);
    rest(r.boxOffsetYBack, s.scale);
    rest(r.boxOffsetZBottom, -(std::max(height, 0.0f) + kSplatReach));
    rest(r.boxOffsetZTop, kSplatReach);
    rest(r.aspectRatio, 1.0f);
    rest(r.fieldOfView, 0.0f);
    rest(r.near, 0.0f);
    rest(r.far, 0.0f);
    rest(r.pitch, 0.0f);
    rest(r.yaw, 0.0f);
    rest(r.roll, 0.0f);
    rest(r.offset, Vector3f{0.0f, 0.0f, 0.0f});
    rest(r.active, 0u);
    r.alphaInit = s.colors[0][3];
    r.alphaMid = s.colors[1][3];
    r.alphaEnd = s.colors[2][3];
    r.lifetimeAttack = s.attack;
    r.lifetimeHold = s.hold;
    r.lifetimeDecay = s.decay;
    r.flags = wem::native::M3ProjectorFlag::Static;
}

/// A game tick: `active` stays off this long between two fires, since a
/// projector spawns a splat only where `active` rises.
constexpr f32 kSplatSwitchGap = 1.0f / 16.0f;

/// The spans a splat's projector is on in: from each fire through its attack
/// and hold (the game holds a model's splat while `active` stays on and decays
/// it when it turns off), each ended a tick before the next fire in its clip,
/// or before a looping clip comes round to one at its start.
std::vector<wem::ShownSpan> ProjectorSpans(const wem::Document& document, u32 node, const GroundSplat& s) {
    std::vector<wem::ShownSpan> spans =
        wem::FiredSpans(document, 0, node, std::max(s.attack + s.hold, kSplatSwitchGap));
    for (std::size_t k = 0; k < spans.size(); ++k) {
        wem::ShownSpan& span = spans[k];
        const wem::Clip& clip = document.clips[span.clip];
        std::size_t first = k;
        while (first > 0 && spans[first - 1].clip == span.clip)
            --first;
        f32 next = span.end + kSplatSwitchGap;
        if (k + 1 < spans.size() && spans[k + 1].clip == span.clip)
            next = spans[k + 1].start;
        else if (clip.looping && spans[first].start < kSplatSwitchGap)
            next = clip.duration;
        const f32 end = std::max(std::min(span.end, next - kSplatSwitchGap), span.start + 0.5f * kSplatSwitchGap);
        span.life -= span.end - end;
        span.end = end;
    }
    return spans;
}

/// How long model @p model plays what a spawn starts: its first clip, as the
/// game plays a spawned model's first sequence and then removes it.
f32 SpawnLife(const wem::Document& document, u32 model) {
    for (const wem::Clip& clip : document.clips)
        if (clip.model == model && !wem::IsGlobalLoop(clip))
            return clip.duration > 0.0f ? clip.duration : 1.0f;
    return 1.0f;
}

/// Marks the `CORN` nodes from @p firstNode on, a spawn model @p from placed
/// on @p spans, with where it fires (`kWc3Fired`): the corn fit starts their
/// effects there rather than with the host's clips.
void MarkFired(wem::Document& document, u32 firstNode, u32 from, const std::vector<wem::ShownSpan>& spans) {
    auto& nodes = document.models.front().nodes.nodes;
    i64 mark = 0;
    for (const wem::Node& node : nodes)
        mark = std::max(mark, node.native.value(kWc3Fired, 0));
    ++mark;
    std::string played;
    for (const wem::Clip& clip : document.clips)
        if (clip.model == from && !wem::IsGlobalLoop(clip)) {
            const std::string& kept = clip.native.text(kWc3ClipName);
            played = kept.empty() ? clip.name : kept;
            break;
        }
    bool any = false;
    for (u32 n = firstNode; n < nodes.size(); ++n)
        if (nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
            nodes[n].native.set(kWc3Fired, mark);
            nodes[n].native.setText(kWc3Fired, played);
            any = true;
        }
    if (!any)
        return;
    const std::string key = kWc3Fired + std::to_string(mark);
    for (const wem::ShownSpan& span : spans) {
        if (span.clip >= document.clips.size())
            continue;
        char text[64];
        std::snprintf(text, sizeof text, "%.6g %.6g %.6g;", span.start, span.end, span.played);
        wem::Clip& clip = document.clips[span.clip];
        clip.native.setText(key, clip.native.text(key) + text);
    }
}

/// `EventObjects`: the event objects of @p document's model that show
/// something, written into it where they fire, before anything restates it --
/// each `SPN` spawn model (its own events written into it first) and each
/// ground splat, as the choice says -- and their keys taken out. Sounds stay
/// events (`CrossSoundEvents`). @p open holds the spawn models being written in above; a
/// projector's texture is baked into @p baked, by its row in @p document.
void InlineEventObjects(wem::Document& document, io::IContentProvider* provider,
                        const io::ReplaceableScene& replaceables, EventObjects choice,
                        std::set<std::string>& open, int depth, std::map<u32, BakedTexture>& baked,
                        M3ExportReport& report) {
    if (choice == EventObjects::Off || provider == nullptr || document.models.empty())
        return;
    struct Fired {
        u32 node = 0;
        wem::EventCategory category = wem::EventCategory::None;
        std::string code;
    };
    std::vector<Fired> fired;
    {
        const wem::NodeTree& tree = document.models.front().nodes;
        for (u32 n = 0; n < tree.size(); ++n) {
            const wem::Node& node = tree.nodes[n];
            const auto* event = std::get_if<wem::EventPayload>(&node.payload);
            if (node.removed || event == nullptr || node.native.find(kSc2WrittenIn) != nullptr)
                continue;
            wem::EventName name{event->category, event->code};
            if (name.category == wem::EventCategory::None)
                name = wem::ParseEventObjectName(node.name);
            if (!name.code.empty() &&
                (name.category == wem::EventCategory::SpawnModel || name.category == wem::EventCategory::Splat ||
                 name.category == wem::EventCategory::Footprint || name.category == wem::EventCategory::UberSplat))
                fired.push_back(Fired{n, name.category, name.code});
        }
    }
    if (fired.empty())
        return;
    io::LoadEventDataFiles(provider);
    const std::size_t ownModels = document.models.size();
    const std::size_t ownTextures = document.textures.size();

    const auto keyOf = [](const std::string& path) {
        return export_text::ForwardSlashes(export_text::Lower(path));
    };
    std::map<std::string, u32> spawned;
    std::set<u32> written;
    int spawns = 0, splats = 0, unfound = 0;
    for (const Fired& f : fired) {
        const std::string& eventName = document.models.front().nodes.nodes[f.node].name;
        u32 from = wem::kInvalidIndex;
        std::vector<wem::ShownSpan> spans;
        if (f.category == wem::EventCategory::SpawnModel) {
            const io::SpnEntry* row = io::FindSpn(f.code);
            // A code with no row spawns nothing in the game (the Definitive
            // buildings' own codes).
            const std::string source = row != nullptr ? row->modelPath : std::string();
            if (source.empty()) {
                ++unfound;
                continue;
            }
            const std::string key = keyOf(source);
            auto it = spawned.find(key);
            if (it == spawned.end()) {
                u32 index = wem::kInvalidIndex;
                if (depth >= kMaxSpawnDepth || open.count(key) != 0) {
                    report.diagnostics.warn(wem::DiagCode::FeatureDropped,
                                            "spawn model '" + source + "' of event '" + eventName +
                                                (open.count(key) != 0 ? "' spawns itself"
                                                                      : "' is too many spawns down") +
                                                "; it was not written in",
                                            wem::ElementRef(wem::ElementKind::Node, f.node));
                } else if (std::optional<::whiteout::mdx::Model> model =
                               ReadChildModel(*provider, source, "spawned", report)) {
                    const std::string stem =
                        io::PathToUtf8(io::FsPathFromUtf8(export_text::ForwardSlashes(source)).stem());
                    io::MdxModelAdapter adapter(std::move(*model), {}, provider);
                    adapter.SetModelPath(source);
                    ExportSubject subject{&adapter, provider, {}, stem};
                    subject.replaceables = replaceables;
                    io::WemExportOptions wemOptions;
                    wemOptions.documentName = stem;
                    M3ExportReport converted;
                    std::optional<wem::Document> child = ConvertThroughWem(subject, wemOptions, converted);
                    report.diagnostics.append(converted.diagnostics);
                    if (child) {
                        // Here, while the model whose they are is known.
                        io::NameReplaceableFiles(*child, ReplaceablesOf(subject), provider);
                        std::map<u32, BakedTexture> own;
                        open.insert(key);
                        InlineEventObjects(*child, provider, replaceables, choice, open, depth + 1, own, report);
                        open.erase(key);
                        TakeHostProfiles(*child, document);
                        const std::size_t rows = document.textures.size();
                        index = wem::AppendDocument(document, std::move(*child), report.diagnostics);
                        for (auto& [row, bake] : own)
                            baked.insert_or_assign(static_cast<u32>(rows + row), std::move(bake));
                    }
                }
                it = spawned.emplace(key, index).first;
            }
            from = it->second;
            if (from != wem::kInvalidIndex)
                spans = wem::FiredSpans(document, 0, f.node, SpawnLife(document, from));
        } else {
            const std::optional<GroundSplat> splat = GroundSplatOf(f.category, f.code);
            if (!splat) {
                ++unfound;
                continue;
            }
            const bool projector = choice == EventObjects::Projectors;
            if (projector && (splat->life[0] != splat->life[1] || splat->life[0] != splat->dying[0] ||
                              splat->dying[0] != splat->dying[1]))
                report.diagnostics.info(wem::DiagCode::LossyKindConversion,
                                        "splat event '" + eventName +
                                            "' flips through its sheet; its projector holds the cell it shows longest",
                                        wem::ElementRef(wem::ElementKind::Node, f.node));
            const f32 height = document.models.front().nodes.worldBind(f.node).translation.z;
            std::optional<tx::Texture> cell = projector ? SplatCell(*provider, *splat) : std::nullopt;
            if (projector && !cell) {
                // A projector over the whole sheet would cast every cell at once.
                report.diagnostics.warn(wem::DiagCode::AssetUnresolved,
                                        "splat event '" + eventName + "': its sheet '" + splat->texture +
                                            "' could not be read, so it casts no projector",
                                        wem::ElementRef(wem::ElementKind::Node, f.node));
                continue;
            }
            const std::string texture =
                cell ? io::PathToUtf8(io::FsPathFromUtf8(export_text::ForwardSlashes(splat->texture)).stem()) + "_" +
                           f.code
                     : splat->texture;
            auto made =
                wem::MdxConverter{}.fromMdx(SplatModel(*splat, projector, height, eventName + "_Splat", texture));
            if (!made.ok() || made->models.empty() || made->models.front().nodes.size() == 0)
                continue;
            if (projector)
                MakeSplatProjector(*made, *splat, height);
            else
                made->models.front().nodes.nodes.front().native.set(::whiteout::models::cross::kWc3GroundSplat,
                                                                    i64{1});
            TakeHostProfiles(*made, document);
            const std::size_t rows = document.textures.size();
            from = wem::AppendDocument(document, std::move(*made), report.diagnostics);
            for (std::size_t row = rows; cell && row < document.textures.size(); ++row)
                if (document.textures[row].path == texture) {
                    baked.insert_or_assign(static_cast<u32>(row),
                                           BakedTexture::BoxFiltered(std::move(*cell), tx::PixelFormat::BC3));
                    break;
                }
            spans = projector ? ProjectorSpans(document, f.node, *splat)
                              : wem::FiredSpans(document, 0, f.node, splat->total());
        }
        if (from == wem::kInvalidIndex || spans.empty())
            continue;
        const u32 nodesBefore = document.models.front().nodes.size();
        const wem::InlineReport placed = wem::InlineModelAt(document, 0, f.node, from, spans);
        report.diagnostics.append(placed.diagnostics);
        if (placed.placements == 0)
            continue;
        if (f.category == wem::EventCategory::SpawnModel)
            MarkFired(document, nodesBefore, from, spans);
        written.insert(f.node);
        (f.category == wem::EventCategory::SpawnModel ? spawns : splats) += 1;
    }

    // A texture each written-in model brought that the model already names
    // (every splat of one sheet) is that one.
    for (std::size_t t = document.textures.size(); t-- > ownTextures;) {
        for (std::size_t same = 0; same < t && !document.textures[t].path.empty(); ++same) {
            const wem::TextureRef& a = document.textures[same];
            const wem::TextureRef& b = document.textures[t];
            if (keyOf(a.path) == keyOf(b.path) && a.replaceableId == b.replaceableId && a.flags == b.flags) {
                wem::RemoveTexture(document, static_cast<u32>(t), static_cast<u32>(same));
                // The rows past it moved down one, the bakes' among them.
                std::map<u32, BakedTexture> moved;
                for (auto& [row, bake] : baked)
                    if (row != t)
                        moved.insert_or_assign(row > t ? row - 1 : row, std::move(bake));
                baked = std::move(moved);
                break;
            }
        }
    }

    // What fires them is in the model now; what was written in keeps its
    // models, but not their keys (see `InlineChildModels`).
    for (wem::Clip& clip : document.clips) {
        if (clip.model == 0) {
            std::erase_if(clip.events, [&](const wem::ClipEvent& event) { return written.count(event.node) != 0; });
            continue;
        }
        clip.events.clear();
        for (wem::SubTrackContainer& container : clip.containers)
            container.subTracks.clear();
    }
    // And the models written in are emptied: their indices stay, and nothing
    // downstream restates a copy no one draws.
    for (std::size_t m = ownModels; m < document.models.size(); ++m) {
        wem::Model& model = document.models[m];
        wem::NodeTree empty;
        empty.rig = model.nodes.rig;
        model.nodes = std::move(empty);
        model.meshes.clear();
        model.animChannels = {};
        model.physics = {};
        model.poseStages.clear();
    }
    if (spawns + splats != 0)
        report.diagnostics.info(wem::DiagCode::LossyKindConversion,
                                std::to_string(spawns) + " spawn and " + std::to_string(splats) +
                                    " splat event object(s) written in where they fire" +
                                    (splats != 0 ? choice == EventObjects::Projectors ? ", splats as projectors"
                                                                                      : ", splats as particles"
                                                 : ""),
                                wem::ElementRef());
    if (unfound != 0)
        report.diagnostics.info(wem::DiagCode::AssetUnresolved,
                                std::to_string(unfound) +
                                    " spawn or splat event object(s) name a code the game's tables do not have; "
                                    "they show nothing in the game either",
                                wem::ElementRef());
    if (depth == 0) {
        report.eventSpawns += spawns;
        report.eventSplats += splats;
    }
}

/// Each Warcraft III sound event of @p document's model made a StarCraft II
/// event object as well: `Evt_Sound`, its option the sound's name in the
/// game's table, the name StarCraft II's War3 Data mod gives that sound (593
/// of the 709 coded rows). Under its Warcraft III name the game skips the key.
void CrossSoundEvents(wem::Document& document, io::IContentProvider* provider, wem::Diagnostics& diagnostics) {
    if (document.models.empty())
        return;
    int crossed = 0;
    for (wem::Node& node : document.models.front().nodes.nodes) {
        auto* event = std::get_if<wem::EventPayload>(&node.payload);
        if (node.removed || event == nullptr || !event->sc2Event.empty())
            continue;
        wem::EventName name{event->category, event->code};
        if (name.category == wem::EventCategory::None)
            name = wem::ParseEventObjectName(node.name);
        if (name.category != wem::EventCategory::Sound || name.code.empty())
            continue;
        if (crossed++ == 0 && provider != nullptr)
            io::LoadEventDataFiles(provider);
        std::string sound = name.code;
        for (const io::EventRow& row : io::ListEventRows(io::EventTable::Sound))
            if (!row.label.empty() && export_text::Lower(row.code) == export_text::Lower(name.code)) {
                sound = row.label;
                break;
            }
        event->sc2Event = "Evt_Sound";
        event->sc2Option = std::move(sound);
    }
    if (crossed != 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(crossed) +
                             " sound event object(s) fire Evt_Sound with their Warcraft III sound's name: a map "
                             "that loads the War3 Data mod plays them, as would one whose data adds sounds of "
                             "those names",
                         wem::ElementRef());
}

/// `ChildModels::Inline`: each model @p document's attachment points carry,
/// converted, its own children written into it first, and written into
/// @p document on its point, playing where the point shows
/// (`wem::InlineAttachedModels`). @p open holds the models being written in
/// above, so one that carries itself stops.
void InlineChildModels(wem::Document& document, io::IContentProvider* provider,
                       const io::ReplaceableScene& replaceables, EventObjects events,
                       std::set<std::string>& open, int depth, std::map<u32, BakedTexture>& baked,
                       M3ExportReport& report) {
    const ChildModelPaths children = ChildModelsOf(document);
    if (children.attached.empty() || provider == nullptr)
        return;
    if (depth >= kMaxSpawnDepth) {
        report.diagnostics.warn(wem::DiagCode::FeatureDropped,
                                "a child model carries models of its own " + std::to_string(kMaxSpawnDepth) +
                                    " levels down; they were not written in",
                                wem::ElementRef());
        return;
    }
    const auto keyOf = [](const std::string& path) {
        return export_text::ForwardSlashes(export_text::Lower(path));
    };
    std::map<std::string, u32> appended;
    for (const std::string& source : children.attached) {
        const std::string key = keyOf(source);
        if (!appended.emplace(key, wem::kInvalidIndex).second)
            continue;
        if (open.count(key) != 0) {
            report.diagnostics.warn(wem::DiagCode::FeatureDropped,
                                    "attached model '" + source + "' carries itself; it was not written in",
                                    wem::ElementRef());
            continue;
        }
        std::optional<::whiteout::mdx::Model> model = ReadChildModel(*provider, source, "attached", report);
        if (!model)
            continue;
        const std::string stem =
            io::PathToUtf8(io::FsPathFromUtf8(export_text::ForwardSlashes(source)).stem());
        io::MdxModelAdapter adapter(std::move(*model), {}, provider);
        adapter.SetModelPath(source);
        ExportSubject subject{&adapter, provider, {}, stem};
        subject.replaceables = replaceables;
        io::WemExportOptions wemOptions;
        wemOptions.documentName = stem;
        M3ExportReport converted;
        std::optional<wem::Document> child = ConvertThroughWem(subject, wemOptions, converted);
        report.diagnostics.append(converted.diagnostics);
        if (!child) {
            report.diagnostics.warn(wem::DiagCode::AssetUnresolved,
                                    "attached model '" + source + "' did not convert: " + converted.error,
                                    wem::ElementRef());
            continue;
        }
        io::NameReplaceableFiles(*child, ReplaceablesOf(subject), provider);
        std::set<std::string> spawning;
        std::map<u32, BakedTexture> own;
        InlineEventObjects(*child, provider, replaceables, events, spawning, depth + 1, own, report);
        open.insert(key);
        InlineChildModels(*child, provider, replaceables, events, open, depth + 1, own, report);
        open.erase(key);
        const std::size_t rows = document.textures.size();
        appended[key] = wem::AppendDocument(document, std::move(*child), report.diagnostics);
        for (auto& [row, bake] : own)
            baked.insert_or_assign(static_cast<u32>(rows + row), std::move(bake));
    }
    for (wem::Node& node : document.models.front().nodes.nodes) {
        auto* attachment = std::get_if<wem::AttachmentPayload>(&node.payload);
        if (node.removed || attachment == nullptr || node.kind != wem::NodeKind::Attachment ||
            attachment->asset.path.empty())
            continue;
        if (const auto it = appended.find(keyOf(attachment->asset.path)); it != appended.end())
            attachment->model = it->second;
    }
    wem::InlineOptions inlineOptions;
    inlineOptions.clock = wem::InlineClock::ShownSpans;
    const wem::InlineReport inlined = wem::InlineAttachedModels(document, 0, inlineOptions);
    report.diagnostics.append(inlined.diagnostics);
    // What was written in keeps its models, but not their keys: those name
    // channel ids of their own tables, which a pass reading every clip would
    // take for the host's.
    for (wem::Clip& clip : document.clips) {
        if (clip.model == 0)
            continue;
        clip.events.clear();
        for (wem::SubTrackContainer& container : clip.containers)
            container.subTracks.clear();
    }
    if (depth == 0)
        report.inlinedModels += static_cast<int>(inlined.placements);
}

/// `ChildModels::Separate`: each model @p document's attachment points carry,
/// written beside it for an actor to place (a building's birth and death
/// models are the actor's to create), and named by none.
void SeparateChildModels(wem::Document& document, const M3ExportRequest& request, M3ExportChain& chain,
                         int depth, M3ExportReport& report) {
    const ChildModelPaths children = ChildModelsOf(document);
    const std::map<std::string, std::string> written =
        ExportChildModels(children.attached, "attached", request, chain, depth, report);
    for (wem::Node& node : document.models.front().nodes.nodes) {
        auto* attachment = std::get_if<wem::AttachmentPayload>(&node.payload);
        if (node.removed || attachment == nullptr || node.kind != wem::NodeKind::Attachment)
            continue;
        const auto it = written.find(attachment->asset.path);
        if (it == written.end())
            continue;
        report.diagnostics.info(wem::DiagCode::FeatureDropped,
                                "attachment '" + node.name + "' carries '" + attachment->asset.path +
                                    "', written as " + it->second +
                                    " for an actor to place; the model does not draw it",
                                wem::ElementRef());
        attachment->asset.path.clear();
    }
}

/// A Warcraft III camera's aim and a collision shape's hit test cross native
/// to native, from the parsed `.mdx`: its keyed target and roll, and the
/// shape's own frame. The emitters crossed inside WEM, in `ConvertWemToM3`.
void CrossEffects(const ::whiteout::mdx::Model& source, io::M3ExportResult& converted,
                  M3ExportReport& report) {
    ::whiteout::models::cross::Wc3EffectOptions effects;
    effects.lengthScale = converted.scale;
    const ::whiteout::models::cross::Wc3EffectReport crossed =
        ::whiteout::models::cross::CrossWc3Effects(source, *converted.staged, converted.map,
                                                   effects, *converted.model);
    report.diagnostics.append(crossed.diagnostics);
    report.cameraRecords = static_cast<int>(crossed.cameraRecords);
    report.hitTests = static_cast<int>(crossed.hitTests);
    report.tightHitTests = static_cast<int>(crossed.tightHitTests);
    if (crossed.camerasAsAuthored != 0)
        report.diagnostics.info(wem::DiagCode::Unspecified,
                                std::to_string(crossed.camerasAsAuthored) +
                                    " camera(s) carry StarCraft II's own fields and were written as authored, "
                                    "looking down their node",
                                wem::ElementRef());
}

/// Whether a path names a texture the target game ships, asked of that game's
/// install alone (EDIT_MODE_SC2_PROFILE_PLAN.md P9): a Heroes texture in a
/// StarCraft II export is still written. Empty where no StarCraft storage is
/// open to ask.
std::function<bool(const std::string&)> GameTextures(io::IContentProvider* provider, wem::ProfileId profile) {
    const auto* storage = dynamic_cast<const io::FileContentProvider*>(provider);
    if (storage == nullptr || storage->Game() != ProductId::Sc2)
        return {};
    for (const std::string& root : storage->OpenCascRoots())
        if (storage->IsHeroesRoot(root) == (profile == wem::ProfileId::Heroes))
            return [storage, root](const std::string& path) { return storage->IsGameFileIn(root, path); };
    return {};
}

/// War3 (Mod) ships Warcraft III's textures, and only StarCraft II loads it.
std::unique_ptr<War3ModCopies> OpenWar3Mod(const M3ExportRequest& request, M3ExportReport& report) {
    if (request.options.profile != wem::ProfileId::Sc2) {
        report.diagnostics.warn(wem::DiagCode::Unspecified,
                                "War3 (Mod) is StarCraft II's; a Heroes of the Storm model "
                                "writes every texture");
        return nullptr;
    }
    War3ModCopies::Opened opened = War3ModCopies::Open(request.starCraft2Install);
    if (!opened.copies) {
        report.diagnostics.warn(wem::DiagCode::Unspecified,
                                "War3 (Mod) textures were asked for, but " + opened.error +
                                    "; every texture is written");
    }
    return std::move(opened.copies);
}

M3ExportReport ExportInChain(const M3ExportRequest& request, M3ExportChain& chain, int depth) {
    M3ExportReport report;
    const ExportSubject& subject = request.subject;
    const M3ExportOptions& options = request.options;

    if (subject.source == nullptr) {
        report.error = "no model on screen";
        return report;
    }
    if (options.profile != wem::ProfileId::Sc2 && options.profile != wem::ProfileId::Heroes) {
        report.error = std::string(wem::Profile(options.profile).displayName) +
                       " is not a StarCraft II profile";
        return report;
    }

    io::WemExportOptions wemOptions;
    wemOptions.documentName = subject.modelName;
    // An item's colour is no map of Diablo II's: it goes as a picture.
    wemOptions.composedMedia = wemOptions.recolouredMediaOnly = options.textures;
    // What the source's own code simulates (Diablo IV's bodies and cloth,
    // Overwatch's cloth) is no rig StarCraft II could run: it goes in as keys.
    wemOptions.bakePhysics = true;
    std::map<u32, ::whiteout::textures::Texture> media;
    std::optional<wem::Document> exported =
        ConvertThroughWem(subject, wemOptions, report, options.clips, nullptr, &media);
    if (!exported)
        return report;
    wem::Document& document = *exported;
    const io::ExportProgress& progress = io::ProgressOr(subject.progress);
    // Authored as Warcraft III, whichever game is the main profile now: its
    // emitters, cameras and hit tests cross, and its conventions are restated.
    const bool warcraft = wem::IsWc3(document.assetSource());
    // An effect the written profile does not hold is the helper it stands as
    // there, and no pass crosses it: what a set Add crossed holds its twins
    // instead (`CrossWc3EffectsToSc2`).
    if (warcraft && !document.models.empty())
        for (wem::Node& node : document.models.front().nodes.nodes)
            if (IsWc3Effect(node.kind) && !wem::HasProfile(node.profiles, options.profile)) {
                node.kind = wem::NodeKind::Helper;
                node.resetPayloadForKind();
            }
    // Cameras and hit tests read a parsed `.mdx` (`CrossEffects`): the drawn
    // one, or, for a document drawn as an `.m3`, the one it writes. Whatever
    // the emitters option says: they are no emitters.
    std::optional<::whiteout::mdx::Model> written;
    const ::whiteout::mdx::Model* source = nullptr;
    if (warcraft) {
        if (const auto* mdx = dynamic_cast<const io::MdxModelAdapter*>(subject.source)) {
            source = &mdx->SourceModel();
        } else if (auto made = wem::MdxConverter{}.toMdx(document, document.assetSource()); made.ok()) {
            written = std::move(*made);
            source = &*written;
        }
    }
    const auto cancelled = [&] {
        if (!progress.Cancelled())
            return false;
        report.error = "the export was cancelled";
        return true;
    };

    SettleD3Looks(document);
    // The models its attachment points carry, written in or beside it as the
    // option says, before anything restates it: what is written in is
    // restated with it. Model particles name theirs with the emitters, below.
    std::map<u32, BakedTexture> eventBakes;
    if (warcraft && options.childModels == ChildModels::Inline) {
        std::set<std::string> open;
        InlineChildModels(document, subject.provider, subject.replaceables, options.eventObjects, open, depth, eventBakes,
                          report);
    } else if (warcraft && options.childModels == ChildModels::Separate) {
        SeparateChildModels(document, request, chain, depth, report);
    }
    // Its spawn and splat events, written in where they fire, before the
    // emitters cross and the PopcornFX effects are fitted: what they carry
    // crosses with the model's own.
    if (warcraft) {
        std::set<std::string> spawning;
        InlineEventObjects(document, subject.provider, subject.replaceables, options.eventObjects, spawning, depth,
                           eventBakes, report);
        CrossSoundEvents(document, subject.provider, report.diagnostics);
    }

    // The game-convention pass: a Warcraft III document gets StarCraft II's
    // spellings — sequence names, the team conventions, and for Reforged the
    // whole inverse PBR bake — before anything downstream reads it. A no-op
    // for every other source.
    Wc3ToSc2Options wc3;
    wc3.replaceables = ReplaceablesOf(subject);
    wc3.sharpenTeamKey = options.sharpenTeamKey;
    wc3.standardRefs = options.standardRefs;
    wc3.restateMaterials = !document.carries(wem::ProfileId::Sc2) && !document.carries(wem::ProfileId::Heroes);
    // A texture sequence's still is the texture its loop starts on, before
    // the bake reads it.
    if (warcraft)
        SettleSequenceStills(document);
    Wc3ToSc2Result restated =
        RestateWc3AsSc2(document, subject.provider, report.diagnostics, wc3);

    // The masked-env folds, the Diablo III alpha-chain merges and its lit
    // glows, baked into new maps while the source's own textures are still
    // resolvable — before the plan renames them.
    std::map<u32, BakedTexture> baked = std::move(restated.baked);
    for (auto& [row, bake] : eventBakes)
        baked.insert_or_assign(row, std::move(bake));
    TakeComposed(std::move(media), baked);
    if (options.textures) {
        progress.Begin(io::ExportStage::BakingTextures);
        BakeMaskedFolds(document, subject.provider, baked, report.diagnostics);
        BakeD3AlphaChains(document, subject.provider, baked, report);
        // The dyes before the glow, which multiplies what they coloured.
        BakeD3Dyes(document, subject.provider, baked, report.diagnostics);
        BakeD3Glow(document, subject.provider, baked, report.diagnostics);
        // A PBR source's surfaces as this profile lights them.
        if (EncodesPbrSurfaces(document, options.profile))
            EncodePbrSurfaces(document, subject.provider, options.profile,
                              {.maxTextureSize = options.maxTextureSize, .reflections = options.reflections}, baked,
                              report.diagnostics);
        else
            BakeOverwatchMaps(document, subject.provider, baked, {}, report.diagnostics);
    }

    const u32 teamGlowMask = options.effects && options.textures
                                 ? AddTeamGlowMask(document, baked)
                                 : wem::kInvalidIndex;

    // A constant-rate UV scroll becomes a keyed global-loop clip; the derive
    // twins its channels into the target set with everything else. Diablo III
    // and World of Warcraft clip names take the StarCraft II vocabulary on the
    // way, as do World of Warcraft attachment points.
    RestateDiabloSequenceNames(document, report.diagnostics);
    RestateM2SequenceNames(document, report.diagnostics);
    RestateM2AttachmentNames(document, report.diagnostics);
    RestatePointsForSc2(document, options.standardRefs, restated, report.diagnostics);
    SynthesizeUvRateClips(document);

    // A converted PopcornFX effect draws its renderers' textures: in the
    // document before the plan names them, so they are written beside it.
    const bool convertCorn = warcraft && options.effects && options.convertCornEffects &&
                             subject.provider != nullptr;
    const corn_fit::ReadFn readGame = [provider = subject.provider](const std::string& path) {
        return provider->ReadFile(path);
    };
    std::map<std::string, std::size_t> cornTextures;
    if (convertCorn)
        for (const std::string& path : corn_fit::CornTextures(document, readGame)) {
            // A renderer may bake its mod into the path (`_hd.w3mod/...`); the
            // storage names the file without it, as the viewer reads it.
            std::string readable = path;
            const std::string lower = export_text::Lower(path);
            if (const std::size_t mod = lower.find(".w3mod/"); lower.rfind('_', 0) == 0 &&
                                                                mod != std::string::npos)
                readable = path.substr(mod + 7);
            std::size_t at = document.textures.size();
            for (std::size_t i = 0; i < document.textures.size(); ++i)
                if (document.textures[i].path == readable)
                    at = i;
            if (at == document.textures.size()) {
                wem::TextureRef ref;
                ref.path = readable;
                ref.key = wem::TexturePath{readable};
                document.textures.push_back(std::move(ref));
            }
            cornTextures.emplace(path, at);
        }
    // A distortion map is a normal map StarCraft II reads with x in alpha (F5):
    // restated so, as a Reforged normal map is, and written beside the model.
    if (convertCorn)
        for (const std::string& path : corn_fit::CornDistortionMaps(document, readGame)) {
            std::string readable = path;
            const std::string lower = export_text::Lower(path);
            if (const std::size_t mod = lower.find(".w3mod/"); lower.rfind('_', 0) == 0 &&
                                                                mod != std::string::npos)
                readable = path.substr(mod + 7);
            wem::TextureRef source;
            source.path = readable;
            source.key = wem::TexturePath{readable};
            std::optional<tx::Texture> rgba = DecodeRgba8(*subject.provider, source);
            if (!rgba) {
                report.diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                        "distortion map '" + readable + "' did not decode");
                continue;
            }
            const std::span<u8> px = rgba->mipData(0);
            for (std::size_t i = 0; i + 3 < px.size(); i += 4) {
                px[i + 3] = px[i + 0];
                px[i + 0] = 255;
                px[i + 2] = 0;
            }
            const std::string stem = ExportTextureStem(subject.provider, readable);
            cornTextures[path] = AddBakedTexture(
                document, baked, stem + "_dxn",
                BakedTexture::BoxFiltered(std::move(*rgba), tx::PixelFormat::BC3));
        }

    // Each texture sequence a video, as War3 (Mod) carries the Lords water:
    // in the document before the plan names it.
    // A StarCraft set *Add* made has crossed its own already, and holds them.
    std::map<u32, SequenceVideo> videos;
    if (warcraft && options.textures) {
        videos = CrossTextureSequences(document, subject.provider, report.diagnostics,
                                       document.carries(options.profile) ? options.profile : wem::ProfileId::Count);
        AdoptDocumentVideos(document, subject.provider, videos);
    }

    // The repoint precedes the conversion (see PlanTextures); the writes can
    // wait until the model exists, so a conversion failure costs no files.
    std::vector<TexturePlan> plans;
    if (options.textures)
        plans = PlanTextures(document, io::PathToUtf8(subject.outPath.stem()), subject.provider, videos,
                             GameTextures(subject.provider, options.profile), report.textures);
    std::map<std::string, std::string> cornTextureNames;
    std::vector<corn_fit::CornNodeFate> cornFates;
    for (const auto& [path, index] : cornTextures)
        cornTextureNames.emplace(path, document.textures[index].path);
    // A colour its keys miss is baked into a life flipbook (P4.6): the fit
    // decides it inside the conversion, past the plan, so its texture is
    // written once the model exists. Without textures written, none is kept.
    std::optional<CornFlipbookTextures> flipbookTextures;
    corn_fit::CornFlipbooks cornFlipbooks;
    if (convertCorn && options.textures) {
        flipbookTextures.emplace(*subject.provider);
        cornFlipbooks.size = [&flipbookTextures](const std::string& path) {
            return flipbookTextures->Size(path);
        };
    }

    // Unconditional: it also puts emitter nodes back under their parents, which
    // their bones need whether or not anything rides them.
    if (warcraft)
        ::whiteout::models::cross::PrepareWc3Effects(document, report.diagnostics,
                                                     options.effects);

    io::M3ExportOptions m3Options;
    m3Options.profile = options.profile;
    m3Options.reduceKeys = ExportKeyReduction(options.reduceKeysPercent);
    m3Options.reduceBones = options.reduceBones;
    m3Options.faceBones = options.faceBones;
    m3Options.bakedKeys = options.bakedKeys;
    m3Options.exactPasses = options.exactPasses;
    m3Options.textureAlphaClasses = std::move(restated.textureAlphaClasses);
    // Warcraft III's emitter, light and camera nodes each move and hide on
    // their own; StarCraft II says that with a bone apiece and a leaf for a
    // visibility that must not reach the node's children.
    m3Options.effectNodeBones = warcraft;
    if (warcraft && options.effects) {
        ::whiteout::models::cross::Wc3EmitterOptions emitters;
        emitters.profile = options.profile;
        emitters.teamGlowMask = teamGlowMask;
        const ChildModelPaths children = ChildModelsOf(document);
        if (options.childModels != ChildModels::Off) {
            emitters.spawnedModels =
                ExportChildModels(children.spawned, "spawned", request, chain, depth, report);
            if (options.childModels == ChildModels::Particles)
                emitters.attachedModels =
                    ExportChildModels(children.attached, "attached", request, chain, depth, report);
        }
        // What a StarCraft set crossed already draws them by: written whatever
        // this export does with the rest.
        ExportChildModels(children.particleFiles, "attached", request, chain, depth, report);
        m3Options.warcraftEmitters = std::move(emitters);
        // The PopcornFX effects, each fitted to records; left alone, their
        // nodes are dropped.
        // A trail laid by distance is fitted to the speeds the game flies the
        // model at, its gaps judged on its sprite's own light (D§7.4); a
        // weather effect is lifted to the height the game's weather gives it.
        std::vector<std::string> spritePaths;
        for (const auto& [path, index] : cornTextures)
            spritePaths.push_back(path);
        if (convertCorn)
            m3Options.crossCorn = [&readGame, &cornTextureNames, &cornFates, &cornFlipbooks,
                                   trail = corn_fit::TrailSpeedOf(readGame, subject.modelName),
                                   weather = corn_fit::WeatherOf(readGame, subject.modelName),
                                   sprite = CornSpriteProfile(*subject.provider, spritePaths)](
                                      wem::Document& staged, wem::Diagnostics& out) {
                cornFates.clear();
                cornFlipbooks.made.clear();
                cornFlipbooks.bytes = 0;
                return corn_fit::CrossCorn(
                    staged, readGame, out,
                    [&](const std::string& path) {
                        const auto it = cornTextureNames.find(path);
                        return it != cornTextureNames.end() ? it->second : path;
                    },
                    &cornFates, trail, sprite, weather, &cornFlipbooks);
            };
    }
    m3Options.keepStagedDocument = source != nullptr;
    // A ragdoll stage bakes through the host's physics, run afresh for the
    // export rather than from wherever the preview left it.
    StagePhysics bakePhysics;
    const wem::StageHooks bakeHooks = bakePhysics.Hooks();
    m3Options.stageHooks = &bakeHooks;
    // The soft bodies' clips, a host of its own on each thread, as `.mdx`'s.
    m3Options.bakePhysics = options.bakePhysics;
    m3Options.bakeHooksFor = &StagePhysics::OwnBakeHooks;
    m3Options.bakeRuns = options.bakeRuns;
    m3Options.progress = subject.progress;
    if (cancelled())
        return report;
    io::M3ExportResult converted = io::ConvertWemToM3(document, m3Options);
    report.diagnostics.append(converted.diagnostics);
    if (!converted.ok()) {
        report.error = converted.error;
        return report;
    }
    report.scale = converted.scale;
    if (converted.keys)
        report.keys = io::DescribeKeyReduction(*converted.keys);
    if (converted.emitters) {
        report.particleRecords = static_cast<int>(converted.emitters->particleRecords);
        report.ribbonRecords = static_cast<int>(converted.emitters->ribbonRecords);
        report.modelParticles = static_cast<int>(converted.emitters->modelParticleRecords);
        report.attachedModels = static_cast<int>(converted.emitters->attachedModelRecords);
    }
    // The PopcornFX effects by effect, its nodes together: how much crosses,
    // and the first reason the rest does not.
    {
        std::vector<std::pair<std::string, std::vector<const corn_fit::CornNodeFate*>>> byEffect;
        for (const corn_fit::CornNodeFate& f : cornFates) {
            report.cornRecords += static_cast<int>(f.records);
            report.cornDrawn += static_cast<int>(f.drawn);
            report.cornCrossed += static_cast<int>(f.crossed);
            auto it = std::find_if(byEffect.begin(), byEffect.end(),
                                   [&](const auto& e) { return e.first == f.effect; });
            if (it == byEffect.end())
                it = byEffect.insert(byEffect.end(), {f.effect, {}});
            it->second.push_back(&f);
        }
        for (const auto& [effect, nodes] : byEffect) {
            const corn_fit::CornNodeFate& f = *nodes.front();
            std::string line = f.node;
            if (nodes.size() > 1)
                line += " and " + std::to_string(nodes.size() - 1) + " more";
            line += " (" + std::filesystem::path(effect).filename().string() + "): ";
            if (f.drawn == 0)
                line += f.stop.empty() ? "draws nothing" : f.stop;
            else
                line += std::to_string(f.crossed) + " of " + std::to_string(f.drawn) +
                        " drawn layers cross" + (f.stop.empty() ? "" : "; " + f.stop);
            report.cornEffects.push_back(std::move(line));
        }
        report.cornLosses = corn_fit::GroupLosses(cornFates);
    }

    StateTargetVolume(restated, converted, *converted.model);

    // A native block names its textures by path, which the plan's repoint of
    // the document does not reach: a StarCraft set *Add* made holds one per
    // material.
    for (const TexturePlan& plan : plans)
        if (plan.sourceKey[0] != '#')
            RenameM3TexturePath(*converted.model, plan.sourceKey, plan.outName);
    StateVideoLayers(*converted.model, document, videos);
    StateFlipbookLayers(*converted.model);

    if (source != nullptr && converted.staged)
        CrossEffects(*source, converted, report);

    // Rest as the model idles: StarCraft II draws the rest before a clip
    // starts, and a WC3 upgrade's parts and effects rest "on".
    if (warcraft) {
        const int rested = RestAsIdle(*converted.model);
        if (rested != 0)
            report.diagnostics.info(wem::DiagCode::LossyKindConversion,
                                    std::to_string(rested) +
                                        " visibility and emission rest value(s) set to the idle "
                                        "sequence's",
                                    wem::ElementRef());
    }

    // The rules the game's editor holds a model to, on the model as it will
    // be written (EDIT_MODE_SC2_PROFILE_PLAN.md S3.6).
    for (const ::whiteout::m3::EditorRuleFailure& failure : ::whiteout::m3::CheckEditorRules(
             *converted.model, options.profile == wem::ProfileId::Heroes ? ::whiteout::m3::Engine::HeroesOfTheStorm
                                                                          : ::whiteout::m3::Engine::StarCraft2))
        report.checks.push_back(failure.rule + ": " + failure.message);
    if (request.checkOnly) {
        if (request.modelOut != nullptr)
            *request.modelOut = std::move(*converted.model);
        report.ok = true;
        return report;
    }

    std::unique_ptr<War3ModCopies> war3;
    if (options.textures && options.war3ModTextures && warcraft)
        war3 = OpenWar3Mod(request, report);

    if (cancelled())
        return report;
    if (options.textures)
        ExportTextures(request, chain.assetRoot, plans, baked, videos, war3.get(), *converted.model,
                       chain.bakedWritten, report);
    if (flipbookTextures)
        for (const corn_fit::LifeFlipbook& flipbook : cornFlipbooks.made) {
            f64 drift = 0.0;
            const EncodedTexture made = flipbookTextures->Write(flipbook, drift);
            if (!made || !WriteFileCreatingDirs(chain.assetRoot / io::FsPathFromUtf8(flipbook.name),
                                                made.bytes)) {
                report.diagnostics.warn(wem::DiagCode::Unspecified,
                                        "the life flipbook '" + flipbook.name +
                                            "' was not written" +
                                            (made ? std::string() : ": " + made.problem));
                ++report.textures.failed;
                continue;
            }
            ++report.textures.exported;
            // Block compression moving a cell's colour by more than this of its
            // light is worth saying (I14: a bake is scored after the round trip).
            constexpr f64 kDriftSaid = 0.05;
            if (drift > kDriftSaid)
                report.diagnostics.warn(wem::DiagCode::Unspecified,
                                        "the life flipbook '" + flipbook.name +
                                            "': block compression moves a cell's colour by " +
                                            std::to_string(drift) + " of its light");
        }
    if (cancelled())
        return report;

    progress.Begin(io::ExportStage::Writing);
    report.error = WriteModelFile(subject.outPath, [&](const std::string& path) {
        ::whiteout::m3::Writer writer;
        writer.write(path, *converted.model);
    });
    if (!report.error.empty())
        return report;

    report.ok = true;
    return report;
}

} // namespace

void RestateClipNamesForM3(wem::Document& document, wem::Diagnostics& diagnostics) {
    if (wem::IsWc3(document.assetSource()))
        RenameSequencesForSc2(document, diagnostics);
    RestateDiabloSequenceNames(document, diagnostics);
    RestateM2SequenceNames(document, diagnostics);
}

M3ExportReport ExportModelAsM3(const M3ExportRequest& request) {
    M3ExportChain chain;
    chain.assetRoot = request.subject.outPath.parent_path();
    return ExportInChain(request, chain, 0);
}

namespace {

/// What a step leaves of @p document's model 0 to tell its own rows by: where
/// they start, and what the step may change of what was there.
struct ModelMark {
    u32 nodes = 0;
    std::vector<std::size_t> sections; ///< Per mesh.
    std::size_t models = 0;
    std::vector<std::vector<wem::ClipEvent>> events; ///< Per clip.
};

ModelMark MarkOf(const wem::Document& document) {
    ModelMark mark;
    const wem::Model& model = document.models.front();
    mark.nodes = model.nodes.size();
    for (const wem::Mesh& mesh : model.meshes)
        mark.sections.push_back(mesh.sections.size());
    mark.models = document.models.size();
    for (const wem::Clip& clip : document.clips)
        mark.events.push_back(clip.events);
    return mark;
}

/// What the export's written-in passes made since @p mark, made @p profile's
/// alone: the new nodes and sections only it draws; the events they stand for,
/// which leave it and keep firing everywhere else; and the children's models,
/// which the passes emptied, taken out.
void HoldWrittenIn(wem::Document& document, const ModelMark& mark, wem::ProfileId profile) {
    const wem::ProfileMask bit = wem::ProfileBit(profile);
    wem::Model& model = document.models.front();
    for (u32 n = mark.nodes; n < model.nodes.size(); ++n)
        model.nodes.nodes[n].profiles &= bit;
    for (std::size_t m = 0; m < model.meshes.size(); ++m)
        for (std::size_t s = m < mark.sections.size() ? mark.sections[m] : 0; s < model.meshes[m].sections.size();
             ++s)
            model.meshes[m].sections[s].profiles &= bit;
    std::set<u32> written;
    for (std::size_t c = 0; c < mark.events.size() && c < document.clips.size(); ++c) {
        wem::Clip& clip = document.clips[c];
        if (clip.model != 0)
            continue;
        for (const wem::ClipEvent& event : mark.events[c])
            if (std::none_of(clip.events.begin(), clip.events.end(),
                             [&](const wem::ClipEvent& kept) { return kept.node == event.node; }))
                written.insert(event.node);
        clip.events = mark.events[c];
    }
    for (const u32 n : written) {
        if (n >= model.nodes.size())
            continue;
        model.nodes.nodes[n].profiles &= ~bit;
        model.nodes.nodes[n].native.set(kSc2WrittenIn, i64{1});
    }
    if (document.models.size() > mark.models) {
        document.models.erase(document.models.begin() + static_cast<std::ptrdiff_t>(mark.models),
                              document.models.end());
        std::erase_if(document.clips, [&](const wem::Clip& clip) { return clip.model >= mark.models; });
    }
    for (wem::Model& each : document.models)
        for (wem::Node& node : each.nodes.nodes)
            if (auto* attachment = std::get_if<wem::AttachmentPayload>(&node.payload);
                attachment != nullptr && attachment->model != wem::kInvalidIndex && attachment->model >= mark.models)
                attachment->model = wem::kInvalidIndex;
}

/// @p staged's clip matching each of @p document's, by name and model.
std::vector<u32> ClipsByName(const wem::Document& document, const wem::Document& staged) {
    std::vector<u32> out(document.clips.size(), wem::kInvalidIndex);
    std::vector<bool> taken(staged.clips.size(), false);
    for (u32 c = 0; c < document.clips.size(); ++c)
        for (u32 s = 0; s < staged.clips.size(); ++s)
            if (!taken[s] && staged.clips[s].name == document.clips[c].name &&
                staged.clips[s].model == document.clips[c].model) {
                out[c] = s;
                taken[s] = true;
                break;
            }
    return out;
}

/// The marks @p staged's first model is told apart by, taken before the
/// crossing: what comes after each is the crossing's.
struct StagedMark {
    u32 nodes = 0;
    std::size_t slots = 0;
    std::size_t materials = 0;
};

/// Each channel of @p from's model 0 moving or hiding node @p source, keyed
/// alike on node @p target of @p into's: @p from is a copy of @p into, its
/// clips the same.
void CopyPlacementChannels(wem::Document& into, const wem::Document& from, u32 source, u32 target) {
    wem::Model& model = into.models.front();
    for (const wem::AnimChannel& lane : from.models.front().animChannels.channels) {
        if (lane.target.kind != wem::TrackTarget::Kind::Node || lane.target.node != source ||
            (lane.target.channel != wem::Channel::Translation && lane.target.channel != wem::Channel::Rotation &&
             lane.target.channel != wem::Channel::Scale && lane.target.channel != wem::Channel::Visibility))
            continue;
        wem::AnimChannel channel = lane;
        channel.id = model.animChannels.nextFreeId();
        channel.target.node = target;
        for (std::size_t c = 0; c < from.clips.size() && c < into.clips.size(); ++c) {
            if (into.clips[c].model != 0)
                continue;
            for (const wem::SubTrackContainer& container : from.clips[c].containers)
                for (const wem::SubTrack& track : container.subTracks) {
                    if (track.channel != lane.id)
                        continue;
                    wem::SubTrack keyed = track;
                    keyed.channel = channel.id;
                    if (into.clips[c].containers.empty())
                        into.clips[c].containers.emplace_back();
                    into.clips[c].containers[0].subTracks.push_back(std::move(keyed));
                }
        }
        model.animChannels.add(channel);
    }
}

/// What the crossing made of @p staged's first model since @p mark, grafted
/// into @p document's as twins @p profile alone holds (see
/// `CrossWc3EffectsToSc2`); @p staged is in @p document's units by now, and
/// @p copy is the document it was staged from. A node the crossing turned
/// into a record gets a twin where it stands, moving and hiding as it does,
/// and leaves the set; one the crossing made hangs off whatever stands for its
/// parent here. Returns how many nodes it added; none when the two disagree on
/// what came before, which a twin's indices would then misname.
int GraftCrossedEffects(wem::Document& document, const wem::Document& copy, const wem::Document& staged,
                        wem::ProfileId profile, const StagedMark& mark, wem::Diagnostics& diagnostics) {
    const wem::ProfileMask bit = wem::ProfileBit(profile);
    wem::Model& model = document.models.front();
    const wem::Model& from = staged.models.front();
    const wem::ProfileMaterialSet* made = from.setFor(profile);
    const wem::ProfileMaterialSet* own = model.setFor(profile);
    const bool texturesAgree =
        staged.textures.size() >= document.textures.size() &&
        std::equal(document.textures.begin(), document.textures.end(), staged.textures.begin(),
                   [](const wem::TextureRef& a, const wem::TextureRef& b) { return a.path == b.path; });
    if (own == nullptr || made == nullptr || !texturesAgree || made->materials.size() < mark.materials ||
        own->materials.size() != mark.materials) {
        diagnostics.warn(wem::DiagCode::Unspecified,
                         "the crossed emitters were not kept: the staged model no longer matches this one");
        return 0;
    }
    for (std::size_t t = document.textures.size(); t < staged.textures.size(); ++t)
        document.textures.push_back(staged.textures[t]);
    std::map<u32, u32> slots;
    for (std::size_t s = mark.slots; s < from.materialSlots.size(); ++s) {
        const u32 slot = model.addSlot(from.materialSlots[s]);
        slots.emplace(static_cast<u32>(s), slot);
        wem::ProfileMaterialSet* set = model.setFor(profile);
        if (s < made->slotBindings.size() && slot < set->slotBindings.size())
            set->slotBindings[slot] = made->slotBindings[s];
    }
    {
        wem::ProfileMaterialSet* set = model.setFor(profile);
        for (std::size_t m = mark.materials; m < made->materials.size(); ++m)
            set->materials.push_back(made->materials[m]);
    }

    std::map<std::string, u32> byName;
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (!model.nodes.nodes[n].removed)
            byName.emplace(model.nodes.nodes[n].name, n);
    const auto unique = [&](const std::string& base) {
        std::string name = base;
        for (int k = 2; byName.count(name) != 0; ++k)
            name = base + "_" + std::to_string(k);
        return name;
    };
    // Staged node -> the node here standing for it: its twin where it was
    // crossed or made, else itself by name.
    std::map<u32, u32> twinOf;
    const auto standIn = [&](u32 s) -> u32 {
        if (const auto it = twinOf.find(s); it != twinOf.end())
            return it->second;
        if (s >= from.nodes.size())
            return wem::kInvalidIndex;
        const auto it = byName.find(from.nodes.nodes[s].name);
        return it != byName.end() ? it->second : wem::kInvalidIndex;
    };
    // The copy's own node by name: what the effects pass made of it before
    // staging, in this document's space and clips.
    std::map<std::string, u32> inCopy;
    for (u32 n = 0; n < copy.models.front().nodes.size(); ++n)
        inCopy.emplace(copy.models.front().nodes.nodes[n].name, n);
    // A staged node's own keys, which only a node the copy lacks reads there.
    std::vector<u32> keyedFromStaged;
    int added = 0;
    for (u32 s = 0; s < from.nodes.size(); ++s) {
        const wem::Node& built = from.nodes.nodes[s];
        if (built.removed)
            continue;
        const bool fresh = s >= mark.nodes;
        u32 owner = wem::kInvalidIndex;
        if (!fresh) {
            if (!IsSc2Record(built.kind))
                continue;
            const auto it = byName.find(built.name);
            if (it == byName.end() || !IsWc3Effect(model.nodes.nodes[it->second].kind))
                continue;
            owner = it->second;
        }
        const auto copied = inCopy.find(built.name);
        // Where it stands: the copy's node, else the staged one under the node
        // standing for its parent.
        wem::Node node = copied != inCopy.end() ? copy.models.front().nodes.nodes[copied->second] : built;
        if (fresh) {
            const u32 parent = built.parent == wem::kInvalidNode ? wem::kInvalidNode : standIn(built.parent);
            if (built.parent != wem::kInvalidNode && parent == wem::kInvalidIndex) {
                diagnostics.warn(wem::DiagCode::FeatureDropped,
                                 "crossed node '" + built.name + "' has nothing here to hang off; it was left out");
                continue;
            }
            node.parent = parent;
            // A Warcraft III effect the crossing hung records off stands as
            // their helper alone, so no export crosses it twice.
            if (parent != wem::kInvalidNode && IsWc3Effect(model.nodes.nodes[parent].kind))
                model.nodes.nodes[parent].profiles &= ~bit;
            if (copied == inCopy.end()) {
                node.pivot = parent != wem::kInvalidNode ? model.nodes.nodes[parent].pivot : node.pivot;
                node.poses.assign(model.nodes.poseSchema.size(), node.local);
                if (parent != wem::kInvalidNode)
                    node.poseMatrices = model.nodes.nodes[parent].poseMatrices;
            }
        }
        node.name = unique(fresh ? built.name : built.name + "_SC2");
        node.kind = built.kind;
        node.payload = built.payload;
        node.native = built.native;
        node.profiles = bit;
        node.removed = false;
        const u32 twin = model.nodes.add(std::move(node));
        byName.emplace(model.nodes.nodes[twin].name, twin);
        twinOf.emplace(s, twin);
        if (copied != inCopy.end())
            CopyPlacementChannels(document, copy, copied->second, twin);
        else
            keyedFromStaged.push_back(s);
        if (!fresh)
            model.nodes.nodes[owner].profiles &= ~bit;
        ++added;
    }
    // Each twin's links and slot, as this model numbers them.
    for (const auto& [s, twin] : twinOf) {
        std::visit(
            [&](auto& payload) {
                using P = std::decay_t<decltype(payload)>;
                if constexpr (std::is_same_v<P, wem::Sc2ParticleEmitterPayload> ||
                              std::is_same_v<P, wem::Sc2RibbonEmitterPayload>) {
                    P::forEachMaterialLink(payload, [&](u32& slot) {
                        if (const auto it = slots.find(slot); it != slots.end())
                            slot = it->second;
                    });
                }
                if constexpr (std::is_same_v<P, wem::Sc2ParticleEmitterPayload>) {
                    P::forEachNodeLink(payload, [&](u32& link, wem::EmitterLink) {
                        if (link == wem::kInvalidNode)
                            return;
                        const u32 here = standIn(link);
                        link = here == wem::kInvalidIndex ? wem::kInvalidNode : here;
                    });
                }
            },
            model.nodes.nodes[twin].payload);
    }

    // Their keyed properties and their materials' fades, each restated for
    // the rule its clip here reads by.
    const std::vector<u32> clipMap = ClipsByName(document, staged);
    const wem::CrossingTolerance tolerance = wem::TolerancesOf(from);
    for (const wem::AnimChannel& lane : from.animChannels.channels) {
        wem::TrackTarget target = lane.target;
        if (target.kind == wem::TrackTarget::Kind::Node) {
            const auto twin = twinOf.find(target.node);
            if (twin == twinOf.end() || target.channel == wem::Channel::Translation ||
                target.channel == wem::Channel::Rotation || target.channel == wem::Channel::Scale)
                continue;
            // The copy's node brought its own (`CopyPlacementChannels`).
            if (target.channel == wem::Channel::Visibility &&
                std::find(keyedFromStaged.begin(), keyedFromStaged.end(), target.node) == keyedFromStaged.end())
                continue;
            target.node = twin->second;
        } else if (target.kind == wem::TrackTarget::Kind::MaterialLayer ||
                   target.kind == wem::TrackTarget::Kind::MaterialFeature) {
            const auto slot = slots.find(target.material.slot);
            if (slot == slots.end())
                continue;
            target.material.slot = slot->second;
        } else {
            continue;
        }
        wem::AnimChannel channel = lane;
        channel.id = model.animChannels.nextFreeId();
        channel.target = target;
        const std::vector<u8> rest = wem::RestValue(staged, 0, lane);
        for (u32 c = 0; c < document.clips.size(); ++c) {
            if (clipMap[c] == wem::kInvalidIndex || document.clips[c].model != 0)
                continue;
            const wem::Clip& clip = staged.clips[clipMap[c]];
            wem::Clip& into = document.clips[c];
            for (const wem::SubTrackContainer& container : clip.containers)
                for (const wem::SubTrack& track : container.subTracks) {
                    if (track.channel != lane.id)
                        continue;
                    wem::SubTrack keyed = clip.readRule == into.readRule
                                              ? track
                                              : wem::RestateTrack(clip, track, lane.valueType, lane.target,
                                                                  into.readRule, tolerance, rest);
                    keyed.channel = channel.id;
                    if (into.containers.empty())
                        into.containers.emplace_back();
                    into.containers[0].subTracks.push_back(std::move(keyed));
                }
        }
        model.animChannels.add(channel);
    }
    return added;
}

/// Each of @p baked, rows of @p document, written under @p folder as a `.dds`
/// and its row renamed to the file; a bake named by a stem alone goes in
/// `Assets/Textures/`, as the export's own do. How many were written.
int WriteBakesBeside(wem::Document& document, const std::map<u32, BakedTexture>& baked, const fs::path& folder,
                     wem::Diagnostics& diagnostics) {
    int written = 0;
    for (const auto& [row, bake] : baked) {
        if (row >= document.textures.size())
            continue;
        wem::TextureRef& ref = document.textures[row];
        std::string path = export_text::ForwardSlashes(ref.path);
        if (path.find('/') == std::string::npos)
            path = "Assets/Textures/" + path;
        const std::size_t dot = path.find_last_of('.');
        if (dot != std::string::npos && dot > path.find_last_of('/'))
            path.resize(dot);
        path += ".dds";
        ref.path = path;
        ref.key = wem::TexturePath{path};
        ref.replaceableId = 0;
        const EncodedTexture made = EncodeBaked(bake);
        if (!made || folder.empty() || !WriteFileCreatingDirs(folder / io::FsPathFromUtf8(path), made.bytes)) {
            diagnostics.warn(wem::DiagCode::Unspecified, "the baked map '" + path + "' was not written");
            continue;
        }
        ++written;
    }
    return written;
}

} // namespace

Sc2EffectsCrossing CrossWc3EffectsToSc2(wem::Document& document, wem::ProfileId profile,
                                        io::IContentProvider* provider, const fs::path& folder,
                                        const std::string& modelName, const Sc2EffectChoices& choices,
                                        wem::Diagnostics& diagnostics) {
    Sc2EffectsCrossing crossing;
    if (!wem::IsStarCraft(profile) || !document.carries(profile) || document.models.empty() ||
        !wem::IsWc3(document.assetSource()) || provider == nullptr)
        return crossing;
    M3ExportReport report;
    std::map<u32, BakedTexture> baked;

    // The export's own written-in passes, then made this set's alone.
    const ModelMark before = MarkOf(document);
    if (choices.childModels == ChildModels::Inline) {
        std::set<std::string> open;
        InlineChildModels(document, provider, choices.replaceables, choices.eventObjects, open, 0, baked, report);
        for (wem::Node& node : document.models.front().nodes.nodes)
            if (const auto* at = std::get_if<wem::AttachmentPayload>(&node.payload);
                at != nullptr && node.kind == wem::NodeKind::Attachment && at->model != wem::kInvalidIndex)
                node.native.set(kSc2ChildWritten, kChildWrittenIn);
        crossing.writtenIn += report.inlinedModels;
    }
    {
        std::set<std::string> spawning;
        InlineEventObjects(document, provider, choices.replaceables, choices.eventObjects, spawning, 0, baked, report);
        crossing.writtenIn += report.eventSpawns + report.eventSplats;
    }
    CrossSoundEvents(document, provider, report.diagnostics);
    HoldWrittenIn(document, before, profile);

    // The children an actor places, or a model particle plays, as files of
    // their own beside the model, as the export writes them.
    M3ExportRequest request;
    request.subject.provider = provider;
    request.subject.outPath = folder / io::FsPathFromUtf8(modelName + ".m3");
    request.subject.modelName = modelName;
    request.options.profile = profile;
    request.options.textures = choices.textures;
    request.options.effects = choices.emitters;
    request.options.convertCornEffects = choices.emitters && choices.popcorn;
    request.options.childModels = choices.childModels;
    request.options.eventObjects = choices.eventObjects;
    request.subject.replaceables = choices.replaceables;
    M3ExportChain chain;
    chain.assetRoot = folder;
    const ChildModelPaths children = ChildModelsOf(document);
    std::map<std::string, std::string> spawnedModels, attachedModels;
    if (!folder.empty() && choices.childModels == ChildModels::Separate)
        crossing.childFiles +=
            static_cast<int>(ExportChildModels(children.attached, "attached", request, chain, 0, report).size());
    if (!folder.empty() && choices.emitters && choices.childModels != ChildModels::Off) {
        spawnedModels = ExportChildModels(children.spawned, "spawned", request, chain, 0, report);
        if (choices.childModels == ChildModels::Particles)
            attachedModels = ExportChildModels(children.attached, "attached", request, chain, 0, report);
        crossing.childFiles += static_cast<int>(spawnedModels.size() + attachedModels.size());
    }

    if (choices.emitters) {
        // Crossed on a copy staged as the export stages it, then grafted back
        // in this document's units.
        wem::Document copy = document;
        ::whiteout::models::cross::PrepareWc3Effects(copy, report.diagnostics, true);
        std::map<u32, BakedTexture> copyBakes;
        const u32 teamGlowMask = AddTeamGlowMask(copy, copyBakes);
        const corn_fit::ReadFn readGame = [provider](const std::string& path) { return provider->ReadFile(path); };
        std::map<std::string, std::string> cornTextureNames;
        std::vector<std::string> spritePaths;
        if (choices.popcorn) {
            for (const std::string& path : corn_fit::CornTextures(copy, readGame)) {
                // A renderer may bake its mod into the path; the storage names
                // the file without it (see `ExportInChain`).
                std::string readable = path;
                const std::string lower = export_text::Lower(path);
                if (const std::size_t mod = lower.find(".w3mod/");
                    lower.rfind('_', 0) == 0 && mod != std::string::npos)
                    readable = path.substr(mod + 7);
                if (std::none_of(copy.textures.begin(), copy.textures.end(),
                                 [&](const wem::TextureRef& ref) { return ref.path == readable; })) {
                    wem::TextureRef ref;
                    ref.path = readable;
                    ref.key = wem::TexturePath{readable};
                    copy.textures.push_back(std::move(ref));
                }
                cornTextureNames.emplace(path, readable);
                spritePaths.push_back(path);
            }
        }
        io::WemStagingOptions staging;
        staging.rescale = wem::RescaleFactorBetween(copy.defaultProfile, profile);
        wem::Document staged;
        const io::WemStagingResult prepared = io::PrepareWemExport(copy, profile, staged, staging);
        if (!prepared.ok()) {
            report.diagnostics.warn(wem::DiagCode::LossyKindConversion,
                                    "no emitter was crossed: this model " + prepared.error);
        } else {
            if (prepared.document != &staged)
                staged = *prepared.document;
            StagedMark mark;
            mark.nodes = staged.models.front().nodes.size();
            mark.slots = staged.models.front().materialSlots.size();
            if (const wem::ProfileMaterialSet* set = staged.models.front().setFor(profile))
                mark.materials = set->materials.size();
            ::whiteout::models::cross::Wc3EmitterOptions emitters;
            emitters.profile = profile;
            emitters.teamGlowMask = teamGlowMask;
            emitters.lengthScale = prepared.rescaled;
            emitters.spawnedModels = spawnedModels;
            emitters.attachedModels = attachedModels;
            std::optional<CornFlipbookTextures> flipbookTextures;
            corn_fit::CornFlipbooks flipbooks;
            if (choices.popcorn) {
                if (choices.textures && !folder.empty()) {
                    flipbookTextures.emplace(*provider);
                    flipbooks.size = [&flipbookTextures](const std::string& path) {
                        return flipbookTextures->Size(path);
                    };
                }
                std::vector<corn_fit::CornNodeFate> fates;
                const auto crossings = corn_fit::CrossCorn(
                    staged, readGame, report.diagnostics,
                    [&](const std::string& path) {
                        const auto it = cornTextureNames.find(path);
                        return it != cornTextureNames.end() ? it->second : path;
                    },
                    &fates, corn_fit::TrailSpeedOf(readGame, modelName), CornSpriteProfile(*provider, spritePaths),
                    corn_fit::WeatherOf(readGame, modelName), &flipbooks);
                crossing.popcorn = static_cast<int>(crossings.size());
                if (!crossings.empty())
                    report.diagnostics.append(
                        ::whiteout::models::cross::PlaceSc2Records(staged, crossings, emitters).diagnostics);
            }
            report.diagnostics.append(::whiteout::models::cross::CrossWc3Emitters(staged, emitters).diagnostics);
            // Back in this document's units, which the set is drawn from.
            if (prepared.rescaled > 0.0f && prepared.rescaled != 1.0f)
                wem::RescaleDocument(staged, 1.0f / prepared.rescaled);
            const std::size_t rows = document.textures.size();
            crossing.twins = GraftCrossedEffects(document, copy, staged, profile, mark, report.diagnostics);
            if (crossing.twins != 0) {
                // The copy's bakes are rows the graft kept by number.
                for (auto& [row, bake] : copyBakes)
                    if (row >= rows && row < document.textures.size())
                        baked.insert_or_assign(row, std::move(bake));
                if (flipbookTextures)
                    for (const corn_fit::LifeFlipbook& flipbook : flipbooks.made) {
                        f64 drift = 0.0;
                        const EncodedTexture made = flipbookTextures->Write(flipbook, drift);
                        if (made && WriteFileCreatingDirs(folder / io::FsPathFromUtf8(flipbook.name), made.bytes))
                            ++crossing.maps;
                        else
                            report.diagnostics.warn(wem::DiagCode::Unspecified,
                                                    "the life flipbook '" + flipbook.name + "' was not written");
                    }
                // A point whose model a model particle now plays.
                for (wem::Node& node : document.models.front().nodes.nodes)
                    if (const auto* at = std::get_if<wem::AttachmentPayload>(&node.payload);
                        at != nullptr && node.kind == wem::NodeKind::Attachment &&
                        attachedModels.count(at->asset.path) != 0)
                        node.native.set(kSc2ChildWritten, kChildParticle);
            }
        }
    }
    crossing.maps += WriteBakesBeside(document, baked, folder, report.diagnostics);
    diagnostics.append(report.diagnostics);
    return crossing;
}

} // namespace whiteout::flakes

#include "texture_bakes.h"

#include "export_text.h"
#include "texture_codec.h"
#include "texture_io.h"

#include "io/ow/ow_wem_maps.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <span>
#include <tuple>

namespace whiteout::flakes {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

std::optional<tx::Texture> DecodeRgba8(io::IContentProvider& provider, const wem::TextureRef& ref) {
    const std::string key = ref.path.empty() ? TextureIdKey(ref) : ref.path;
    if (key.empty())
        return std::nullopt;
    TextureDecode decoded = ReadDecodedTexture(provider, ContentRefForKey(key));
    if (decoded.texture)
        decoded.texture->format(tx::PixelFormat::RGBA8);
    return std::move(decoded.texture);
}

std::optional<Vector4f> MeanRgba(io::IContentProvider& provider, const wem::TextureRef& ref) {
    const std::optional<tx::Texture> image = DecodeRgba8(provider, ref);
    if (!image)
        return std::nullopt;
    const std::span<const u8> px = image->mipData(0);
    const std::size_t texels = px.size() / 4;
    if (texels == 0)
        return std::nullopt;
    double sum[4] = {0, 0, 0, 0};
    for (std::size_t p = 0; p < texels; ++p)
        for (int c = 0; c < 4; ++c)
            sum[c] += px[p * 4 + static_cast<std::size_t>(c)];
    const auto mean = [&](int c) { return static_cast<f32>(sum[c] / (255.0 * texels)); };
    return Vector4f{mean(0), mean(1), mean(2), mean(3)};
}

std::array<f32, 4> SampleBilinear(const tx::Texture& image, Vector2f uv, bool wrapU, bool wrapV) {
    const i32 w = static_cast<i32>(image.width());
    const i32 h = static_cast<i32>(image.height());
    const std::span<const u8> px = image.mipData(0);
    const f32 x = uv.x * static_cast<f32>(w) - 0.5f;
    const f32 y = uv.y * static_cast<f32>(h) - 0.5f;
    const i32 x0 = static_cast<i32>(std::floor(x));
    const i32 y0 = static_cast<i32>(std::floor(y));
    const f32 fx = x - static_cast<f32>(x0);
    const f32 fy = y - static_cast<f32>(y0);
    const auto texel = [&](i32 tx, i32 ty) {
        tx = wrapU ? ((tx % w) + w) % w : std::clamp(tx, 0, w - 1);
        ty = wrapV ? ((ty % h) + h) % h : std::clamp(ty, 0, h - 1);
        return px.data() + (static_cast<std::size_t>(ty) * w + tx) * 4;
    };
    const u8* a = texel(x0, y0);
    const u8* b = texel(x0 + 1, y0);
    const u8* c = texel(x0, y0 + 1);
    const u8* d = texel(x0 + 1, y0 + 1);
    std::array<f32, 4> out{};
    for (int k = 0; k < 4; ++k) {
        out[k] = ((a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy) /
                 255.0f;
    }
    return out;
}

std::string BakeStem(const wem::Document& document, u32 index) {
    std::string stem = document.textures[index].path;
    if (!stem.empty())
        stem = io::PathToUtf8(io::FsPathFromUtf8(export_text::ForwardSlashes(stem)).stem());
    // An id-keyed texture has no name; `<model>_<index>` is what the export
    // writes such a texture as, and "texture_0" collides across models.
    if (stem.empty())
        stem = (document.name.empty() ? std::string("texture") : document.name) + "_" +
               std::to_string(index);
    return stem;
}

u32 AddBakedTexture(wem::Document& document, std::map<u32, BakedTexture>& baked, std::string path,
                    tx::Texture pixels, const BakedChannels& channels) {
    return AddBakedTexture(document, baked, std::move(path),
                           BakedTexture(std::move(pixels), tx::PixelFormat::BC3, channels));
}

u32 AddBakedTexture(wem::Document& document, std::map<u32, BakedTexture>& baked, std::string path,
                    BakedTexture bake) {
    // Two bakes of one source (a base folded with two env maps) must not share
    // a file: the second write would replace the first.
    const auto taken = [&](const std::string& name) {
        const std::string key = export_text::Lower(name);
        return std::any_of(document.textures.begin(), document.textures.end(),
                           [&](const wem::TextureRef& ref) { return export_text::Lower(ref.path) == key; });
    };
    if (taken(path)) {
        u32 suffix = 2;
        while (taken(path + "_" + std::to_string(suffix)))
            ++suffix;
        path += "_" + std::to_string(suffix);
    }
    const u32 index = static_cast<u32>(document.textures.size());
    wem::TextureRef ref;
    ref.path = std::move(path);
    ref.key = wem::TexturePath{ref.path};
    document.textures.push_back(std::move(ref));
    baked.insert_or_assign(index, std::move(bake));
    return index;
}

BakedTexture OrmBake(tx::Texture orm) {
    orm.setKind(tx::TextureKind::Multikind);
    orm.setChannelKind(tx::Channel::R, tx::TextureKind::AmbientOcclusion);
    orm.setChannelKind(tx::Channel::G, tx::TextureKind::Roughness);
    orm.setChannelKind(tx::Channel::B, tx::TextureKind::Metalness);
    orm.setChannelKind(tx::Channel::A, tx::TextureKind::AlphaMask); // the team mask
    orm.setSrgb(false);
    return BakedTexture::Declared(std::move(orm), tx::PixelFormat::BC3);
}

BakedTexture MatteOrm() {
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, 4, 4);
    const std::span<u8> dst = out.mipData(0);
    for (usize p = 0; p < dst.size(); p += 4) {
        dst[p] = dst[p + 1] = 255;
        dst[p + 2] = dst[p + 3] = 0;
    }
    return OrmBake(std::move(out));
}

int WriteBakedBeside(wem::Document& document, const std::map<u32, BakedTexture>& baked,
                     const std::filesystem::path& folder, wem::Diagnostics& diagnostics) {
    int written = 0;
    for (const auto& [index, map] : baked) {
        if (index >= document.textures.size()) {
            continue;
        }
        wem::TextureRef& ref = document.textures[index];
        const usize dot = ref.path.find_last_of('.');
        const usize slash = ref.path.find_last_of("/\\");
        const std::string stem =
            dot != std::string::npos && (slash == std::string::npos || dot > slash) ? ref.path.substr(0, dot) : ref.path;
        if (ref.path != stem + ".dds") {
            ref.path = stem + ".dds";
            ref.key = wem::TexturePath{ref.path};
        }
        const EncodedTexture made = EncodeBaked(map);
        if (!made || !WriteFileCreatingDirs(folder / io::FsPathFromUtf8(ref.path), made.bytes)) {
            diagnostics.warn(wem::DiagCode::Unspecified, "the baked map '" + ref.path + "' was not written");
            continue;
        }
        ++written;
    }
    return written;
}

/// The directional mean an env sample is approximated by, times @p gain: the
/// central half-disk, not the full area. A sphere map's lookup lands near the
/// CENTRE for anything facing the viewer (reflect(view, n) ≈ view there), so
/// the rim — half the area, and authored dark on every sheen sprite — barely
/// gets sampled; the area mean dims plates the native render brightens.
///
/// Stored values, not linear light: the fold is World of Warcraft's, and WoW
/// samples its colour maps raw and multiplies them as stored. A linear ×2 of
/// TitanArgus' mid-grey armor sheen is 0.69 — it darkened the plates the
/// game brightens (1.20 stored).
///
/// @p byAlpha weights each texel by its own alpha, for a stage that adds
/// `t1·t1.a`.
std::array<f32, 3> CentreDiskMean(const tx::Texture& env, f32 gain, bool byAlpha) {
    constexpr f32 kHalfDiskRadiusSquared = 0.25f;
    const std::span<const u8> px = env.mipData(0);
    const std::size_t w = env.width(), h = env.height();
    double sum[3] = {0, 0, 0};
    std::size_t count = 0;
    for (std::size_t y = 0; y < h; ++y) {
        const f32 dy = (static_cast<f32>(y) - h * 0.5f) / (h * 0.5f);
        for (std::size_t x = 0; x < w; ++x) {
            const f32 dx = (static_cast<f32>(x) - w * 0.5f) / (w * 0.5f);
            if (dx * dx + dy * dy > kHalfDiskRadiusSquared)
                continue;
            const std::size_t p = (y * w + x) * 4;
            const double weight = byAlpha ? px[p + 3] / 255.0 : 1.0;
            for (int c = 0; c < 3; ++c)
                sum[c] += px[p + static_cast<std::size_t>(c)] / 255.0 * weight;
            ++count;
        }
    }
    std::array<f32, 3> k{};
    for (int c = 0; c < 3; ++c)
        k[c] = count > 0 ? gain * static_cast<f32>(sum[c] / static_cast<double>(count)) : gain;
    return k;
}

namespace {

/// `t0 · lerp(k, 1, t0.a)` on the stored values, alpha kept.
tx::Texture FoldEnvIntoBase(const tx::Texture& base, const std::array<f32, 3>& k) {
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, base.width(), base.height());
    const std::span<const u8> src = base.mipData(0);
    const std::span<u8> dst = out.mipData(0);
    const std::size_t count = src.size() / 4;
    for (std::size_t p = 0; p < count; ++p) {
        const f32 a = src[p * 4 + 3] / 255.0f;
        for (int c = 0; c < 3; ++c) {
            const std::size_t at = p * 4 + static_cast<std::size_t>(c);
            const f32 folded = src[at] / 255.0f * (a + k[c] * (1.0f - a));
            dst[at] = static_cast<u8>(std::clamp(folded, 0.0f, 1.0f) * 255.0f + 0.5f);
        }
        dst[p * 4 + 3] = src[p * 4 + 3];
    }
    return out;
}

/// `t0 + k` on the stored values, alpha kept.
tx::Texture AddIntoBase(const tx::Texture& base, const std::array<f32, 3>& k) {
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, base.width(), base.height());
    const std::span<const u8> src = base.mipData(0);
    const std::span<u8> dst = out.mipData(0);
    for (std::size_t at = 0; at < src.size(); ++at) {
        const std::size_t c = at % 4;
        dst[at] = c == 3 ? src[at]
                         : static_cast<u8>(std::clamp(src[at] / 255.0f + k[c], 0.0f, 1.0f) * 255.0f +
                                           0.5f);
    }
    return out;
}

bool IsEnv(const wem::CombinerStage& stage) {
    return wem::IsEnvironmentMapping(stage.input.mapping);
}

/// The stage a chain's colour starts from: its first explicit-UV stage.
wem::CombinerStage* SeedOf(wem::CombinersBody& body) {
    for (wem::CombinerStage& stage : body.stages) {
        if (!IsEnv(stage))
            return stage.input.hasTexture() ? &stage : nullptr;
    }
    return nullptr;
}

} // namespace

/// WoW's `Opaque_Mod2xNA_Alpha` family is `c·t0·lerp(t1·N, 1, t0.a)` — the env
/// sample MODULATES the base where the base map's alpha opens. No M3 env op
/// can spell that: Mod's mask blackens the closed regions, Lerp REPLACES the
/// base with the raw env sample (taurenprimalist's golden plates turned
/// silver), and Add adds it untinted (same wash, brighter). No MDX pass reads
/// another pass's alpha at all. Every dynamic spelling loses the base's own
/// colour, which is what the eye reads.
///
/// So the fold is baked: the env sample is approximated by its directional
/// mean (the flat colour a sphere map averages to over a convex body — the
/// PBR bake's own `MeanLinearRgb` argument), and the diffuse becomes
/// `t0 · lerp(mean(t1)·N, 1, t0.a)`, written as a NEW texture so the other
/// materials sharing t0 (the tauren's cutout) keep the original. The masked
/// stage then collapses to `Pass` and the diffuse layer points at the baked
/// map. What is lost is the view-dependence of the sheen; what is kept is its
/// colour, which the env-layer spellings all got wrong.
///
/// Runs on the source profile set BEFORE the derive (the derive copies the
/// rewritten chain), and only where both maps decode — a material the
/// provider cannot feed keeps the declarative env+mask crossing instead.
void BakeMaskedFolds(wem::Document& document, io::IContentProvider* provider,
                     std::map<u32, BakedTexture>& baked, wem::Diagnostics& diagnostics) {
    if (provider == nullptr)
        return;

    // (seed texture, env texture, N-in-halves) → the baked document index, so
    // materials sharing one fold bake it once.
    std::map<std::tuple<u32, u32, int>, u32> made;

    for (wem::Model& model : document.models) {
        for (wem::ProfileMaterialSet& set : model.profileSets) {
            for (wem::Material& material : set.materials) {
                // `InitCommon`, not `MutableCommon`: the bake restates what
                // the native block already says, and marking the block stale
                // blinded every later native reading — the alpha-chain bake's
                // combine codes and the `_pma` mode both sit there.
                wem::CombinersBody* body = material.InitCommon().combiners();
                if (body == nullptr)
                    continue;
                std::size_t seed = body->stages.size();
                for (std::size_t i = 0; i < body->stages.size(); ++i) {
                    if (!IsEnv(body->stages[i])) {
                        seed = i;
                        break;
                    }
                }
                if (seed >= body->stages.size() || !body->stages[seed].input.hasTexture())
                    continue;
                wem::CombinerStage& seedStage = body->stages[seed];

                for (wem::CombinerStage& stage : body->stages) {
                    const bool masked = stage.rgb == wem::CombinerOp::MaskedMod ||
                                        stage.rgb == wem::CombinerOp::MaskedMod2x;
                    if (!masked || !IsEnv(stage) || !stage.input.hasTexture())
                        continue;
                    const f32 n = stage.rgb == wem::CombinerOp::MaskedMod2x ? 2.0f : 1.0f;
                    const std::tuple<u32, u32, int> foldKey{seedStage.input.texture,
                                                            stage.input.texture,
                                                            static_cast<int>(n * 2.0f)};
                    if (const auto hit = made.find(foldKey); hit != made.end()) {
                        seedStage.input.texture = hit->second;
                        stage.rgb = wem::CombinerOp::Pass;
                        continue;
                    }
                    if (seedStage.input.texture >= document.textures.size() ||
                        stage.input.texture >= document.textures.size())
                        continue;

                    std::optional<tx::Texture> base =
                        DecodeRgba8(*provider, document.textures[seedStage.input.texture]);
                    std::optional<tx::Texture> env =
                        DecodeRgba8(*provider, document.textures[stage.input.texture]);
                    if (!base || !env) {
                        // The declarative env+mask crossing stays; say so once.
                        diagnostics.info(
                            wem::DiagCode::LossyKindConversion,
                            "a masked env fold could not bake (texture unreadable); the env "
                            "layer approximation stands");
                        continue;
                    }

                    const u32 index = AddBakedTexture(
                        document, baked, BakeStem(document, seedStage.input.texture) + "_fold",
                        FoldEnvIntoBase(*base, CentreDiskMean(*env, n)),
                        // Written through `toSrgb`; the alpha is the base's own.
                        {tx::TextureKind::Diffuse, tx::TextureKind::TransparencyMask, true});
                    made.emplace(foldKey, index);
                    seedStage.input.texture = index;
                    stage.rgb = wem::CombinerOp::Pass;
                }
            }
        }
    }
}

/// The nightborne's skin adds a scrolling rune map through a sphere map
/// (`Combiners_Opaque_AddAlpha_Alpha`, vertex shader `Diffuse_T1_Env`): a sheen
/// that follows the view. A layer without the environment mapping samples the
/// rune map through the body's own UVs instead, and it landed as a white patch
/// down one leg. Its directional mean is what the sheen averages to over a
/// convex body, the same approximation the masked fold makes, added to the base
/// on a NEW texture so other materials sharing the base keep it. The `_Alpha`
/// variant also scales the add by the base's alpha, which the chain no longer
/// says (both rows import as `AddAlpha`); shipped bases are nearly opaque
/// there, so the add goes on whole.
void TakeComposed(std::map<u32, tx::Texture> media, std::map<u32, BakedTexture>& baked) {
    for (auto& [index, pixels] : media) {
        // One that says what it holds is taken at its word; the rest are colours.
        const bool normal = pixels.kind() == tx::TextureKind::Normal;
        const bool packed = pixels.kind() == tx::TextureKind::Multikind && !pixels.isSrgb();
        if (normal || packed)
            baked.insert_or_assign(index, BakedTexture::Declared(std::move(pixels), normal ? tx::PixelFormat::BC5
                                                                                           : tx::PixelFormat::BC3));
        else
            baked.insert_or_assign(index,
                                   BakedTexture(std::move(pixels), tx::PixelFormat::BC3,
                                                {tx::TextureKind::Diffuse, tx::TextureKind::AlphaMask, true}));
    }
}

void BakeOrmGlow(wem::Document& document, io::IContentProvider* provider, std::map<u32, BakedTexture>& baked,
                 wem::Diagnostics& diagnostics) {
    if (provider == nullptr)
        return;
    const auto toLinear = [](f32 c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); };
    const auto toSrgb = [](f32 c) {
        c = std::clamp(c, 0.0f, 1.0f);
        return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    };
    std::map<std::pair<u32, u32>, u32> made; // (albedo, orm) -> the bake
    for (wem::Model& model : document.models) {
        std::map<u32, i64> glowOf; // by material slot
        for (const wem::Mesh& mesh : model.meshes)
            for (const wem::MeshSection& section : mesh.sections)
                if (const i64 ppm = section.native.value("glowPpm", 0); ppm > 0)
                    glowOf[section.materialSlot] = std::max(glowOf[section.materialSlot], ppm);
        for (const auto& [slot, ppm] : glowOf) {
            for (wem::ProfileMaterialSet& set : model.profileSets) {
                if (slot >= set.slotBindings.size() || !set.slotBindings[slot].bound(set.defaultLook))
                    continue;
                wem::Material& material = set.materials[set.slotBindings[slot].byLook[set.defaultLook]];
                wem::PbrDeferredBody* body = material.MutableCommon().pbr();
                const wem::TextureInput* base = body != nullptr ? body->find(wem::PbrSlot::BaseColor) : nullptr;
                const wem::TextureInput* orm = body != nullptr ? body->find(wem::PbrSlot::Orm) : nullptr;
                if (base == nullptr || orm == nullptr || !base->hasTexture() || !orm->hasTexture() ||
                    base->texture >= document.textures.size() || orm->texture >= document.textures.size())
                    continue;
                const std::pair<u32, u32> key{base->texture, orm->texture};
                u32 index = 0;
                if (const auto hit = made.find(key); hit != made.end()) {
                    index = hit->second;
                } else {
                    const auto own = baked.find(key.first);
                    const std::optional<tx::Texture> a =
                        own != baked.end() ? std::optional(own->second.texture)
                                           : DecodeRgba8(*provider, document.textures[key.first]);
                    const std::optional<tx::Texture> m = DecodeRgba8(*provider, document.textures[key.second]);
                    if (!a || !m) {
                        diagnostics.info(wem::DiagCode::TextureUnresolved,
                                         material.name + ": the albedo or the ORM did not decode; its glow is left out");
                        continue;
                    }
                    const u32 w = a->width();
                    const u32 h = a->height();
                    tx::Texture glow = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h);
                    const std::span<const u8> src = a->mipData(0);
                    const std::span<u8> dst = glow.mipData(0);
                    for (u32 y = 0; y < h; ++y) {
                        for (u32 x = 0; x < w; ++x) {
                            const Vector2f uv{(static_cast<f32>(x) + 0.5f) / static_cast<f32>(w),
                                              (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h)};
                            const f32 open = 1.0f - SampleBilinear(*m, uv, true, true)[3];
                            const std::size_t p = (static_cast<std::size_t>(y) * w + x) * 4;
                            // In linear light, as the shader multiplies.
                            for (std::size_t c = 0; c < 3; ++c)
                                dst[p + c] = static_cast<u8>(
                                    std::lround(toSrgb(toLinear(src[p + c] / 255.0f) * open) * 255.0f));
                            dst[p + 3] = 255;
                        }
                    }
                    index = AddBakedTexture(document, baked, BakeStem(document, key.first) + "_glow", std::move(glow),
                                            {tx::TextureKind::Emissive, tx::TextureKind::Unused, true});
                    made.emplace(key, index);
                }
                wem::TextureInput input = *base;
                input.texture = index;
                input.colorSpace = wem::ColorSpace::Srgb;
                body->set(wem::PbrSlot::Emissive, input);
                const f32 strength = static_cast<f32>(static_cast<f64>(ppm) * 1e-6);
                body->emissiveFactor = {strength, strength, strength};
            }
        }
    }
}

void BakeOverwatchMaps(wem::Document& document, io::IContentProvider* provider, std::map<u32, BakedTexture>& baked,
                       const io::OwRestating& restating, wem::Diagnostics& diagnostics) {
#if WDX_ENABLE_OVERWATCH
    using Holds = io::OwMadeMap::Holds;
    const io::OwPlaceMap place = [&](const io::OwMadeMap& map) -> u32 {
        std::optional<tx::Texture> pixels = map.pixels();
        if (!pixels)
            return wem::kInvalidIndex;
        if (map.holds == Holds::Orm) {
            pixels->setKind(tx::TextureKind::Multikind);
            pixels->setChannelKind(tx::Channel::R, tx::TextureKind::AmbientOcclusion);
            pixels->setChannelKind(tx::Channel::G, tx::TextureKind::Roughness);
            pixels->setChannelKind(tx::Channel::B, tx::TextureKind::Metalness);
            // Without a reflectance a mask of nothing: an unused channel comes out full.
            pixels->setChannelKind(tx::Channel::A, restating.reflectance ? tx::TextureKind::Specular
                                                                         : tx::TextureKind::AlphaMask);
            return AddBakedTexture(document, baked, map.stem,
                                   BakedTexture::Declared(std::move(*pixels), tx::PixelFormat::BC3));
        }
        if (map.holds == Holds::Normal) {
            // The whole texture's kind: its chain is not one a channel.
            pixels->setKind(tx::TextureKind::Normal);
            return AddBakedTexture(document, baked, map.stem,
                                   BakedTexture::Declared(std::move(*pixels), tx::PixelFormat::BC5));
        }
        return AddBakedTexture(document, baked, map.stem, std::move(*pixels),
                               map.holds == Holds::Color
                                   ? BakedChannels{tx::TextureKind::Diffuse, tx::TextureKind::TransparencyMask, true}
                                   : BakedChannels{tx::TextureKind::Emissive, tx::TextureKind::Unused, true});
    };
    if (const u32 made = io::RestateOwMaps(document, wem::ProfileId::Generic, restating, provider, place, diagnostics);
        made != 0)
        diagnostics.info(wem::DiagCode::Unspecified, std::to_string(made) + " map(s) restated from Overwatch's");
#else
    (void)document, (void)provider, (void)baked, (void)restating, (void)diagnostics;
#endif
}

void BakeEnvAdds(wem::Document& document, io::IContentProvider* provider,
                 std::map<u32, BakedTexture>& baked, wem::Diagnostics& diagnostics) {
    if (provider == nullptr)
        return;

    // (seed texture, env texture, weighted by alpha) → the baked document index.
    std::map<std::tuple<u32, u32, bool>, u32> made;
    for (wem::Model& model : document.models) {
        for (wem::ProfileMaterialSet& set : model.profileSets) {
            for (wem::Material& material : set.materials) {
                wem::CombinersBody* body = material.InitCommon().combiners();
                if (body == nullptr)
                    continue;
                wem::CombinerStage* seed = SeedOf(*body);
                if (seed == nullptr)
                    continue;
                for (wem::CombinerStage& stage : body->stages) {
                    const bool adds = stage.rgb == wem::CombinerOp::Add ||
                                      stage.rgb == wem::CombinerOp::AddAlpha;
                    if (!adds || !IsEnv(stage) || !stage.input.hasTexture() ||
                        stage.alpha != wem::CombinerOp::Pass)
                        continue;
                    const bool byAlpha = stage.rgb == wem::CombinerOp::AddAlpha;
                    const std::tuple<u32, u32, bool> key{seed->input.texture, stage.input.texture,
                                                         byAlpha};
                    if (const auto hit = made.find(key); hit != made.end()) {
                        seed->input.texture = hit->second;
                        stage.rgb = wem::CombinerOp::Pass;
                        continue;
                    }
                    if (seed->input.texture >= document.textures.size() ||
                        stage.input.texture >= document.textures.size())
                        continue;
                    std::optional<tx::Texture> base =
                        DecodeRgba8(*provider, document.textures[seed->input.texture]);
                    std::optional<tx::Texture> env =
                        DecodeRgba8(*provider, document.textures[stage.input.texture]);
                    if (!base || !env) {
                        diagnostics.info(wem::DiagCode::LossyKindConversion,
                                         "an environment-mapped add could not bake (texture "
                                         "unreadable); it samples the mesh UVs instead");
                        continue;
                    }
                    std::array<f32, 3> k = CentreDiskMean(*env, 1.0f, byAlpha);
                    for (f32& v : k)
                        v *= stage.input.weight;
                    const u32 index = AddBakedTexture(
                        document, baked, BakeStem(document, seed->input.texture) + "_envadd",
                        AddIntoBase(*base, k),
                        {tx::TextureKind::Diffuse, tx::TextureKind::TransparencyMask, true});
                    made.emplace(key, index);
                    seed->input.texture = index;
                    stage.rgb = wem::CombinerOp::Pass;
                }
            }
        }
    }
}

namespace {

/// What an animation without a key of @p channel in it shows is the rest, 1, so
/// a track counts only where every animation keys it or a global loop does.
std::array<f32, 3> TrackPeak(const wem::Document& document, u32 model, const wem::AnimChannel& channel, u32 lanes) {
    std::array<f32, 3> peak{0, 0, 0};
    bool everywhere = true;
    bool somewhere = false;
    bool global = false;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        bool keyed = false;
        for (const wem::SubTrackContainer& container : clip.containers) {
            const wem::SubTrack* track = container.find(channel.id);
            if (track == nullptr || track->keyCount() == 0 || !track->wellSized(channel.valueType))
                continue;
            keyed = true;
            const auto* values = reinterpret_cast<const f32*>(track->values.data());
            const usize stride = static_cast<usize>(wem::ValuesPerKey(track->interp)) * lanes;
            for (usize k = 0; k < track->keyCount(); ++k)
                for (u32 c = 0; c < lanes; ++c)
                    peak[c] = std::max(peak[c], values[k * stride + c]);
        }
        if (wem::hasFlag(clip.flags, wem::ClipFlags::WorldClocked))
            global = global || keyed;
        else
            everywhere = everywhere && keyed;
        somewhere = somewhere || keyed;
    }
    return (everywhere && somewhere) || global ? peak : std::array<f32, 3>{1, 1, 1};
}

} // namespace

TintFold FoldTint(const wem::Document& document, u32 model,
                  const std::function<bool(const wem::TrackTarget&)>& drives, const std::array<f32, 4>& reach) {
    TintFold fold;
    std::array<f32, 4> left = reach;
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels) {
        const bool colour = channel.target.channel == wem::Channel::Color &&
                            channel.valueType == wem::geom::AttrType::F32x3;
        const bool alpha = channel.target.channel == wem::Channel::Alpha &&
                           channel.valueType == wem::geom::AttrType::F32;
        if (!(colour || alpha) || !drives(channel.target))
            continue;
        const u32 lanes = colour ? 3 : 1;
        const u32 first = colour ? 0 : 3;
        const std::array<f32, 3> peak = TrackPeak(document, model, channel, lanes);
        std::array<f32, 3> gain{1, 1, 1};
        for (u32 c = 0; c < lanes; ++c) {
            const f32 taken = std::clamp(peak[c], 1.0f / std::max(left[first + c], 1.0f), 1.0f);
            left[first + c] *= taken;
            fold.tint[first + c] *= taken;
            gain[c] = 1.0f / taken;
        }
        if (gain != std::array<f32, 3>{1, 1, 1})
            fold.gains.emplace_back(channel.id, gain);
    }
    return fold;
}

void ApplyFold(wem::Document& document, u32 model, const TintFold& fold) {
    for (const auto& [id, gain] : fold.gains) {
        const wem::AnimChannel* channel = document.models[model].animChannels.find(id);
        if (channel == nullptr)
            continue;
        const usize lanes = channel->valueType == wem::geom::AttrType::F32x3 ? 3 : 1;
        for (wem::Clip& clip : document.clips) {
            if (clip.model != model)
                continue;
            for (wem::SubTrackContainer& container : clip.containers)
                for (wem::SubTrack& track : container.subTracks) {
                    if (track.channel != id || !track.wellSized(channel->valueType))
                        continue;
                    // Values and tangents alike: the curve is scaled whole.
                    auto* values = reinterpret_cast<f32*>(track.values.data());
                    for (usize v = 0; v < track.values.size() / sizeof(f32); ++v)
                        values[v] *= gain[v % lanes];
                }
        }
    }
}

} // namespace whiteout::flakes

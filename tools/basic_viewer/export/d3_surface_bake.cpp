#include "d3_surface_bake.h"

#include "texture_bakes.h"

#include "io/d3/d3_types.h"

#include <whiteout/models/wem/materials/native.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <variant>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

const wem::native::D3Material* D3NativeOf(const wem::Material& material) {
    if (material.nativeKind() != wem::NativeKind::D3 || !material.NativeIsAuthoritative())
        return nullptr;
    return std::get_if<wem::native::D3Material>(&material.Native());
}

/// `ActorIrrad.fx` and `Actor.fx`: the programs whose glow is inside the light
/// and whose gloss weights a reflection. The import makes the same split.
bool ActorFamily(const wem::native::D3Material& d3) {
    if (d3.opaquePasses.empty())
        return false;
    const std::string& fx = d3.opaquePasses.front().effectFile;
    return fx == "ActorIrrad.fx" || fx == "Actor.fx";
}

f32 Luma(const std::array<f32, 4>& c) {
    return 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
}

/// `albedo * glow`, at the albedo's size: retail samples the glow at the
/// diffuse's coordinate, so one uv addresses both. Multiplied as stored --
/// Diablo III's frame is gamma, and so is its product.
tx::Texture BakeGlowProduct(const tx::Texture& albedo, const tx::Texture& glow, bool wrapU,
                            bool wrapV) {
    const u32 w = albedo.width();
    const u32 h = albedo.height();
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h);
    const std::span<const u8> src = albedo.mipData(0);
    const std::span<u8> dst = out.mipData(0);
    for (u32 y = 0; y < h; ++y) {
        const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h);
        for (u32 x = 0; x < w; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(w);
            const std::array<f32, 4> g = SampleBilinear(glow, Vector2f{u, v}, wrapU, wrapV);
            const std::size_t p = (static_cast<std::size_t>(y) * w + x) * 4;
            for (int c = 0; c < 3; ++c)
                dst[p + c] = static_cast<u8>(std::clamp(src[p + c] * g[c] + 0.5f, 0.0f, 255.0f));
            dst[p + 3] = 255;
        }
    }
    return out;
}

/// How the gloss map's sheen becomes Reforged's own reflection. Not an
/// identity -- the two lighting models share no term -- but a measured
/// direction: gloss maps sit near 0.09 on average with metal trims at 0.4
/// and up, and what Diablo III paints there is an added reflection at half
/// weight over the unlit albedo, which a part-metal, smoother texel spells and
/// a bare, fully rough one does not.
std::array<u8, 4> OrmOfGloss(f32 gloss) {
    const f32 rough = 1.0f - 0.8f * std::clamp(gloss * 2.0f, 0.0f, 1.0f);
    const f32 metal = std::clamp(gloss * 1.5f, 0.0f, 1.0f);
    const auto byte = [](f32 x) { return static_cast<u8>(x * 255.0f + 0.5f); };
    // Occlusion one, team mask zero: Diablo III has no team colour.
    return {255, byte(rough), byte(metal), 0};
}

tx::Texture BakeGlossOrm(const tx::Texture& gloss) {
    const u32 w = gloss.width();
    const u32 h = gloss.height();
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h);
    const std::span<const u8> src = gloss.mipData(0);
    const std::span<u8> dst = out.mipData(0);
    for (std::size_t p = 0; p < static_cast<std::size_t>(w) * h; ++p) {
        const f32 g = Luma({src[p * 4] / 255.0f, src[p * 4 + 1] / 255.0f, src[p * 4 + 2] / 255.0f, 1.0f});
        const std::array<u8, 4> orm = OrmOfGloss(g);
        std::copy(orm.begin(), orm.end(), dst.begin() + static_cast<std::ptrdiff_t>(p * 4));
    }
    return out;
}

/// An ORM as one, its channels declared so the mip chain filters each its own way.
BakedTexture OrmBake(tx::Texture orm) {
    orm.setKind(tx::TextureKind::Multikind);
    orm.setChannelKind(tx::Channel::R, tx::TextureKind::AmbientOcclusion);
    orm.setChannelKind(tx::Channel::G, tx::TextureKind::Roughness);
    orm.setChannelKind(tx::Channel::B, tx::TextureKind::Metalness);
    orm.setChannelKind(tx::Channel::A, tx::TextureKind::AlphaMask); // the team mask, zero
    orm.setSrgb(false);
    return BakedTexture::Declared(std::move(orm), tx::PixelFormat::BC3);
}

tx::Texture FlatOrm() {
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, 4, 4);
    const std::span<u8> dst = out.mipData(0);
    const std::array<u8, 4> orm = OrmOfGloss(0.0f);
    for (std::size_t p = 0; p < 16; ++p)
        std::copy(orm.begin(), orm.end(), dst.begin() + static_cast<std::ptrdiff_t>(p * 4));
    return out;
}

/// What `toMdx`'s `isPlainColour` will send through the classic program: a
/// base colour and nothing else, an emissive bound to the same map at most.
bool PlainColour(const wem::PbrDeferredBody& body) {
    const wem::TextureInput* base = body.find(wem::PbrSlot::BaseColor);
    if (base == nullptr || !base->hasTexture())
        return false;
    for (const auto& [slot, input] : body.slots) {
        if (!input.hasTexture() || slot == wem::PbrSlot::BaseColor)
            continue;
        if (slot == wem::PbrSlot::Emissive && input.texture == base->texture)
            continue;
        return false;
    }
    return true;
}

} // namespace

void BakeD3Glow(wem::Document& document, io::IContentProvider* provider,
                std::map<u32, BakedTexture>& baked, wem::Diagnostics& diagnostics) {
    if (provider == nullptr)
        return;
    // (albedo, glow) -> the bake: a look's variants share their maps.
    std::map<std::pair<u32, u32>, u32> made;
    for (wem::Model& model : document.models) {
        for (wem::ProfileMaterialSet& set : model.profileSets) {
            for (wem::Material& material : set.materials) {
                const wem::native::D3Material* d3 = D3NativeOf(material);
                if (d3 == nullptr || !ActorFamily(*d3))
                    continue;
                // `InitCommon`: the bake restates what the block says, and a
                // stale block would blind the exporters' own native readings.
                wem::LegacyDeferredBody* body = material.InitCommon().legacy();
                if (body == nullptr)
                    continue;
                const wem::TextureInput* albedo = body->find(wem::LegacySlot::Diffuse);
                const wem::TextureInput* glow = body->find(wem::LegacySlot::Emissive);
                if (albedo == nullptr || glow == nullptr || !albedo->hasTexture() ||
                    !glow->hasTexture() || glow->texture >= document.textures.size() ||
                    albedo->texture >= document.textures.size())
                    continue;
                const std::pair<u32, u32> key{albedo->texture, glow->texture};
                u32 index = 0;
                if (const auto hit = made.find(key); hit != made.end()) {
                    index = hit->second;
                } else {
                    const std::optional<tx::Texture> a = DecodeRgba8(*provider, document.textures[key.first]);
                    const std::optional<tx::Texture> g = DecodeRgba8(*provider, document.textures[key.second]);
                    if (!a || !g) {
                        diagnostics.info(wem::DiagCode::TextureUnresolved,
                                         material.name + ": the glow or its albedo did not decode; the "
                                                         "glow crosses unmultiplied");
                        continue;
                    }
                    index = AddBakedTexture(document, baked, BakeStem(document, key.second) + "_lit",
                                            BakeGlowProduct(*a, *g, glow->wrapU == wem::WrapMode::Repeat,
                                                            glow->wrapV == wem::WrapMode::Repeat),
                                            {tx::TextureKind::Emissive, tx::TextureKind::Unused, true});
                    made.emplace(key, index);
                }
                wem::TextureInput input = *glow;
                input.texture = index;
                body->set(wem::LegacySlot::Emissive, input);
            }
        }
    }
}

void BakeD3StaticSheen(wem::Document& document, io::IContentProvider* provider,
                       std::map<u32, BakedTexture>& baked, wem::Diagnostics& diagnostics) {
    // With nothing to bake from, the reflection still has to go: unmasked, it
    // would add the whole sphere map over every surface.
    if (provider == nullptr) {
        for (wem::Model& model : document.models)
            for (wem::ProfileMaterialSet& set : model.profileSets)
                for (wem::Material& material : set.materials)
                    if (D3NativeOf(material) != nullptr)
                        if (wem::LegacyDeferredBody* body = material.InitCommon().legacy())
                            body->environmentFactor = 0.0f;
        return;
    }
    // A map this export already made is in `baked`, not behind the provider.
    const auto pixels = [&](u32 texture) -> std::optional<tx::Texture> {
        if (const auto made = baked.find(texture); made != baked.end())
            return made->second.texture;
        if (texture >= document.textures.size())
            return std::nullopt;
        return DecodeRgba8(*provider, document.textures[texture]);
    };
    // (emissive or none, gloss, env) -> the bake.
    std::map<std::tuple<u32, u32, u32>, u32> made;
    for (wem::Model& model : document.models) {
        for (wem::ProfileMaterialSet& set : model.profileSets) {
            for (wem::Material& material : set.materials) {
                const wem::native::D3Material* d3 = D3NativeOf(material);
                if (d3 == nullptr || !ActorFamily(*d3))
                    continue;
                wem::LegacyDeferredBody* body = material.InitCommon().legacy();
                if (body == nullptr || body->environmentFactor <= 0.0f)
                    continue;
                const wem::TextureInput* env = body->find(wem::LegacySlot::Environment);
                const wem::TextureInput* gloss = body->find(wem::LegacySlot::EnvironmentMask);
                if (env == nullptr || gloss == nullptr || !env->hasTexture() || !gloss->hasTexture())
                    continue;
                const wem::TextureInput* glow = body->find(wem::LegacySlot::Emissive);
                const u32 lit = glow != nullptr && glow->hasTexture() ? glow->texture : wem::kInvalidIndex;
                const std::tuple<u32, u32, u32> key{lit, gloss->texture, env->texture};
                u32 index = 0;
                if (const auto hit = made.find(key); hit != made.end()) {
                    index = hit->second;
                } else {
                    const std::optional<tx::Texture> e = pixels(env->texture);
                    const std::optional<tx::Texture> g = pixels(gloss->texture);
                    const std::optional<tx::Texture> l =
                        lit != wem::kInvalidIndex ? pixels(lit) : std::nullopt;
                    if (!e || !g || (lit != wem::kInvalidIndex && !l)) {
                        diagnostics.info(wem::DiagCode::TextureUnresolved,
                                         material.name + ": the reflection's maps did not decode; it "
                                                         "stays unexpressed");
                        continue;
                    }
                    const std::array<f32, 3> k = CentreDiskMean(*e, body->environmentFactor);
                    // At the larger of the two, both addressed by the diffuse's uv.
                    const tx::Texture& size = l && l->width() * l->height() > g->width() * g->height() ? *l : *g;
                    const u32 w = size.width();
                    const u32 h = size.height();
                    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h);
                    const std::span<u8> dst = out.mipData(0);
                    const bool wrapU = gloss->wrapU == wem::WrapMode::Repeat;
                    const bool wrapV = gloss->wrapV == wem::WrapMode::Repeat;
                    for (u32 y = 0; y < h; ++y) {
                        const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h);
                        for (u32 x = 0; x < w; ++x) {
                            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(w);
                            const std::array<f32, 4> gs = SampleBilinear(*g, Vector2f{u, v}, wrapU, wrapV);
                            const std::array<f32, 4> ls =
                                l ? SampleBilinear(*l, Vector2f{u, v}, wrapU, wrapV) : std::array<f32, 4>{};
                            const std::size_t p = (static_cast<std::size_t>(y) * w + x) * 4;
                            for (int c = 0; c < 3; ++c)
                                dst[p + c] = static_cast<u8>(
                                    std::clamp(ls[c] + gs[c] * k[c], 0.0f, 1.0f) * 255.0f + 0.5f);
                            dst[p + 3] = 255;
                        }
                    }
                    index = AddBakedTexture(document, baked, BakeStem(document, gloss->texture) + "_sheen",
                                            std::move(out),
                                            {tx::TextureKind::Emissive, tx::TextureKind::Unused, true});
                    made.emplace(key, index);
                }
                wem::TextureInput input = glow != nullptr ? *glow : *gloss;
                input.texture = index;
                body->set(wem::LegacySlot::Emissive, input);
                body->emissiveFactor = Vector4f{1, 1, 1, 1};
                // Zero, not removed: the slots' ordinals key the UV features.
                body->environmentFactor = 0.0f;
            }
        }
    }
}

void BakeD3AsReforgedPbr(wem::Document& document, io::IContentProvider* provider,
                         std::map<u32, BakedTexture>& baked, wem::Diagnostics& diagnostics) {
    if (provider == nullptr || !document.carries(wem::ProfileId::Diablo3))
        return;
    // The derive `StageWemDocument` would run, run here so there are PBR slots
    // to fill; a document already carrying the target is left alone by both.
    if (!document.carries(wem::ProfileId::Wc3Reforged)) {
        document.declare(wem::ProfileId::Wc3Reforged);
        const wem::DeriveResult derived =
            wem::DeriveProfile(document, wem::ProfileId::Diablo3, wem::ProfileId::Wc3Reforged);
        diagnostics.append(derived.diagnostics);
        if (!derived.ok)
            return;
    }

    std::map<u32, u32> glossOrm; // gloss texture -> its ORM
    std::optional<u32> flat;
    for (wem::Model& model : document.models) {
        const wem::ProfileMaterialSet* d3Set = model.setFor(wem::ProfileId::Diablo3);
        wem::ProfileMaterialSet* wc3Set = model.setFor(wem::ProfileId::Wc3Reforged);
        // `DeriveProfile` pushes one material per source material, in order.
        if (d3Set == nullptr || wc3Set == nullptr ||
            d3Set->materials.size() != wc3Set->materials.size())
            continue;
        for (std::size_t m = 0; m < d3Set->materials.size(); ++m) {
            const wem::Material& source = d3Set->materials[m];
            if (D3NativeOf(source) == nullptr || source.Common().legacy() == nullptr)
                continue;
            wem::PbrDeferredBody* body = wc3Set->materials[m].MutableCommon().pbr();
            if (body == nullptr)
                continue;
            const wem::LegacyDeferredBody& legacy = *source.Common().legacy();
            const wem::TextureInput* gloss = legacy.find(wem::LegacySlot::EnvironmentMask);
            const bool sheen = gloss != nullptr && gloss->hasTexture() &&
                               gloss->texture < document.textures.size() &&
                               legacy.environmentFactor > 0.0f;
            // A plain colour map goes out through the classic program, which
            // reads no ORM; one bound here would make it an HD surface.
            if (!sheen && PlainColour(*body))
                continue;
            std::optional<u32> index;
            if (sheen) {
                if (const auto hit = glossOrm.find(gloss->texture); hit != glossOrm.end()) {
                    index = hit->second;
                } else {
                    const std::optional<tx::Texture> map = DecodeRgba8(*provider, document.textures[gloss->texture]);
                    if (!map) {
                        diagnostics.info(wem::DiagCode::TextureUnresolved,
                                         source.name + ": the gloss map did not decode; the surface goes out "
                                                       "rough and bare");
                    } else {
                        index = AddBakedTexture(document, baked, BakeStem(document, gloss->texture) + "_orm",
                                                OrmBake(BakeGlossOrm(*map)));
                        glossOrm.emplace(gloss->texture, *index);
                    }
                }
            }
            if (!index) {
                if (!flat)
                    flat = AddBakedTexture(document, baked, document.name + "_d3_orm", OrmBake(FlatOrm()));
                index = flat;
            }
            wem::TextureInput input;
            if (gloss != nullptr)
                input = *gloss;
            input.texture = *index;
            input.colorSpace = wem::ColorSpace::Linear;
            body->set(wem::PbrSlot::Orm, input);
            // The map is the whole answer; the derive's constant factors would scale it.
            body->metallicFactor = 1.0f;
            body->roughnessFactor = 1.0f;
        }
    }
}

std::vector<std::array<f32, 2>> D3StageGains(const wem::Material& material) {
    const wem::native::D3Material* d3 = D3NativeOf(material);
    const wem::CombinersBody* body = material.Common().combiners();
    if (d3 == nullptr || body == nullptr || d3->opaquePasses.empty())
        return {};
    const wem::native::D3RenderState& pass = d3->opaquePasses.front();
    // A modulate's units digit is its output gain (legacy.md F3).
    const auto gainOf = [&pass](u32 tag) {
        for (const wem::native::D3ShaderTagValue& value : pass.shaderParams) {
            if (value.tagId != tag)
                continue;
            const u32 code = static_cast<u32>(value.value);
            if (code / 10 != 2)
                return 1.0f;
            const u32 units = code % 10;
            return units == 5 || units == 7 ? 4.0f : units == 4 || units == 6 ? 2.0f : 1.0f;
        }
        return 1.0f;
    };
    const auto stated = [&pass](u32 tag) {
        return std::any_of(pass.shaderParams.begin(), pass.shaderParams.end(),
                           [tag](const wem::native::D3ShaderTagValue& value) { return value.tagId == tag; });
    };
    // The stages the import kept, by the same walk: a declared type the block
    // gives no combine code is no stage.
    std::vector<std::array<f32, 2>> gains;
    for (std::size_t s = 0; s < pass.textureStages.size() && s < io::kD3MaxChainStages; ++s) {
        const u32 rgb = io::kD3TagStageColor + static_cast<u32>(s);
        const u32 alpha = io::kD3TagStageAlpha + static_cast<u32>(s);
        if (pass.textureStages[s].contentStage == 0 || (!stated(rgb) && !stated(alpha)))
            continue;
        gains.push_back({gainOf(rgb), gainOf(alpha)});
    }
    if (gains.size() != body->stages.size())
        return {};
    return gains;
}

} // namespace whiteout::flakes

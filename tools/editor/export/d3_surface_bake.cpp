#include "d3_surface_bake.h"

#include "texture_bakes.h"

#include "io/d3/d3_types.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/materials/native.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <optional>
#include <set>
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

/// `lerp(albedo, ramp(mask.x, row), mask.z)` at the albedo's size: the actor
/// programs sample the mask at the diffuse's coordinate, and the ramp's rows
/// are a palette, read at a row's centre and never between two.
tx::Texture BakeDyed(const tx::Texture& albedo, const tx::Texture& mask, const tx::Texture& ramp, f32 row,
                     bool wrapU, bool wrapV) {
    const u32 w = albedo.width();
    const u32 h = albedo.height();
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h);
    const std::span<const u8> src = albedo.mipData(0);
    const std::span<u8> dst = out.mipData(0);
    for (u32 y = 0; y < h; ++y) {
        const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h);
        for (u32 x = 0; x < w; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(w);
            const std::array<f32, 4> m = SampleBilinear(mask, Vector2f{u, v}, wrapU, wrapV);
            const std::array<f32, 4> r = SampleBilinear(ramp, Vector2f{m[0], row}, false, false);
            const std::size_t p = (static_cast<std::size_t>(y) * w + x) * 4;
            for (int c = 0; c < 3; ++c) {
                const f32 base = src[p + c];
                dst[p + c] = static_cast<u8>(std::clamp(base + (r[c] * 255.0f - base) * m[2] + 0.5f, 0.0f, 255.0f));
            }
            dst[p + 3] = src[p + 3];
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

/// `TAG_VS_EDGEALPHA`: 1 and 4 fade to nothing at the silhouette, 2 and 5 from it.
constexpr u32 kTagEdgeAlpha = 0xA0005u;
/// The sub-object's own scale on `edgealphaParams.x`, a float, 1 when absent.
constexpr u32 kTagEdgeSharpness = 0x30100u;
/// The ramp's texel centres span n.v from 0 to 1.
constexpr u32 kRampWidth = 64;

/// The power of a silhouette fade, `pow(n.v, 2 * edgealphaParams.x)`, or
/// nothing for a material with none.
std::optional<f32> SilhouettePower(const wem::native::D3Material& d3) {
    if (d3.opaquePasses.empty())
        return std::nullopt;
    const auto& pass = d3.opaquePasses.front().shaderParams;
    if (std::none_of(pass.begin(), pass.end(), [](const wem::native::D3ShaderTagValue& tag) {
            return tag.tagId == kTagEdgeAlpha && (tag.value == 1 || tag.value == 4);
        }))
        return std::nullopt;
    f32 sharpness = 1.0f;
    for (const wem::native::D3TagValue& tag : d3.shaderParams)
        if (tag.tagId == kTagEdgeSharpness)
            sharpness = std::bit_cast<f32>(tag.value);
    return 2.0f * sharpness;
}

/// The one textured input of a chain or a legacy body, or null.
wem::TextureInput* SoleTexture(wem::CommonMaterial& common) {
    wem::TextureInput* found = nullptr;
    bool many = false;
    const auto take = [&](wem::TextureInput& input) {
        if (input.hasTexture()) {
            many = many || found != nullptr;
            found = &input;
        }
    };
    if (wem::CombinersBody* chain = common.combiners())
        for (wem::CombinerStage& stage : chain->stages)
            take(stage.input);
    else if (wem::LegacyDeferredBody* legacy = common.legacy())
        for (auto& slot : legacy->slots)
            take(slot.second);
    return many ? nullptr : found;
}

/// The colour a texture holds everywhere, within block-compression noise.
std::optional<std::array<u8, 4>> OneColour(const tx::Texture& image) {
    const std::span<const u8> px = image.mipData(0);
    if (px.size() < 4)
        return std::nullopt;
    std::array<u8, 4> lo{255, 255, 255, 255};
    std::array<u8, 4> hi{0, 0, 0, 0};
    for (std::size_t p = 0; p + 3 < px.size(); p += 4) {
        for (std::size_t c = 0; c < 4; ++c) {
            lo[c] = std::min(lo[c], px[p + c]);
            hi[c] = std::max(hi[c], px[p + c]);
        }
    }
    std::array<u8, 4> mid{};
    for (std::size_t c = 0; c < 4; ++c) {
        if (hi[c] - lo[c] > 4)
            return std::nullopt;
        mid[c] = static_cast<u8>((lo[c] + hi[c] + 1) / 2);
    }
    return mid;
}

/// @p colour faded by `n.v` to @p power along u: in the alpha, or in the
/// colour where the pass adds without reading one.
tx::Texture RimRamp(const std::array<u8, 4>& colour, bool inAlpha, f32 power) {
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, kRampWidth, 4);
    const std::span<u8> dst = out.mipData(0);
    for (u32 x = 0; x < kRampWidth; ++x) {
        const f32 fade = std::pow(static_cast<f32>(x) / static_cast<f32>(kRampWidth - 1), power);
        std::array<u8, 4> texel = colour;
        for (std::size_t c = inAlpha ? 3 : 0; c < (inAlpha ? 4u : 3u); ++c)
            texel[c] = static_cast<u8>(std::lround(colour[c] * fade));
        for (u32 y = 0; y < 4; ++y)
            std::copy(texel.begin(), texel.end(), dst.begin() + (static_cast<std::ptrdiff_t>(y) * kRampWidth + x) * 4);
    }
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

void SettleD3Looks(wem::Document& document) {
    for (wem::Model& model : document.models) {
        wem::ProfileMaterialSet* set = model.setFor(wem::ProfileId::Diablo3);
        if (set == nullptr)
            continue;
        std::map<std::pair<u32, u32>, u32> settled; // (slot, look) -> the slot its pieces take
        for (wem::Mesh& mesh : model.meshes) {
            for (wem::MeshSection& section : mesh.sections) {
                const i64 wanted = section.native.value("lookOverride", -1);
                const u32 slot = section.materialSlot;
                if (wanted < 0 || wanted == set->defaultLook || slot >= set->slotBindings.size() ||
                    !set->slotBindings[slot].bound(static_cast<u32>(wanted)))
                    continue;
                const u32 look = static_cast<u32>(wanted);
                const auto [own, fresh] = settled.try_emplace({slot, look}, wem::kInvalidIndex);
                if (fresh) {
                    own->second = model.addSlot(model.materialSlots[slot] + " " + set->looks.looks[look].name);
                    for (wem::ProfileMaterialSet& each : model.profileSets) {
                        each.resizeBindings(model.materialSlots.size());
                        each.slotBindings[own->second] = each.slotBindings[slot];
                    }
                    set->slotBindings[own->second].byLook[set->defaultLook] = set->slotBindings[slot].byLook[look];
                }
                section.materialSlot = own->second;
                section.native.set("lookOverride", static_cast<i64>(set->defaultLook));
            }
        }
    }
}

void BakeD3Dyes(wem::Document& document, io::IContentProvider* provider, std::map<u32, BakedTexture>& baked,
                wem::Diagnostics& diagnostics) {
    if (provider == nullptr)
        return;
    constexpr i32 kHeroTintType = 54;
    // Dye 0 is undyed, 1 hidden; 2..22 are the ramp's 21 rows.
    constexpr i64 kFirstDye = 2;
    constexpr i64 kRows = 21;
    std::optional<std::optional<tx::Texture>> ramp; // read at the first dyed piece
    std::map<std::tuple<u32, i32, i64>, u32> made;   // (albedo, mask, dye) -> the bake
    for (wem::Model& model : document.models) {
        wem::ProfileMaterialSet* set = model.setFor(wem::ProfileId::Diablo3);
        if (set == nullptr)
            continue;
        std::map<std::pair<u32, i64>, u32> dyedSlot; // (slot, dye) -> the slot its pieces take
        for (wem::Mesh& mesh : model.meshes) {
            for (wem::MeshSection& section : mesh.sections) {
                const i64 dye = section.native.value("dye", 0);
                if (dye < kFirstDye || dye >= kFirstDye + kRows)
                    continue;
                const u32 slot = section.materialSlot;
                if (const auto hit = dyedSlot.find({slot, dye}); hit != dyedSlot.end()) {
                    section.materialSlot = hit->second;
                    continue;
                }
                if (slot >= set->slotBindings.size() || !set->slotBindings[slot].bound(set->defaultLook))
                    continue;
                const wem::Material& material = set->materials[set->slotBindings[slot].byLook[set->defaultLook]];
                const wem::native::D3Material* d3 = D3NativeOf(material);
                const wem::LegacyDeferredBody* body = material.Common().legacy();
                const wem::TextureInput* albedo = body != nullptr ? body->find(wem::LegacySlot::Diffuse) : nullptr;
                if (d3 == nullptr || albedo == nullptr || !albedo->hasTexture() ||
                    albedo->texture >= document.textures.size())
                    continue;
                const auto mask = std::find_if(d3->uber.textures.begin(), d3->uber.textures.end(),
                                               [](const wem::native::D3TextureEntry& entry) {
                                                   return entry.type == kHeroTintType && entry.texture.id >= 0;
                                               });
                if (mask == d3->uber.textures.end())
                    continue;
                if (!ramp) {
                    wem::TextureRef ref;
                    if (const u32 id = provider->FileIdForPath("Base/Textures/dye_ramp.tex"))
                        ref.key = wem::TextureFileDataId{id};
                    else
                        ref.path = "Textures/dye_ramp.tex";
                    ramp = DecodeRgba8(*provider, ref);
                    if (!*ramp)
                        diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                         "the dye ramp did not read; dyed pieces cross undyed");
                }
                if (!*ramp)
                    continue;
                const std::tuple<u32, i32, i64> key{albedo->texture, mask->texture.id, dye};
                u32 index = 0;
                if (const auto hit = made.find(key); hit != made.end()) {
                    index = hit->second;
                } else {
                    wem::TextureRef maskRef;
                    maskRef.key = wem::TextureSnoId{static_cast<u32>(mask->texture.group),
                                                    static_cast<u32>(mask->texture.id)};
                    const std::optional<tx::Texture> a = DecodeRgba8(*provider, document.textures[albedo->texture]);
                    const std::optional<tx::Texture> m = DecodeRgba8(*provider, maskRef);
                    if (!a || !m) {
                        diagnostics.info(wem::DiagCode::TextureUnresolved,
                                         material.name + ": the dye mask or its albedo did not decode; the "
                                                         "piece crosses undyed");
                        continue;
                    }
                    const f32 row = (static_cast<f32>(dye - kFirstDye) + 0.5f) / static_cast<f32>(kRows);
                    index = AddBakedTexture(document, baked,
                                            BakeStem(document, albedo->texture) + "_dye" + std::to_string(dye),
                                            BakeDyed(*a, *m, **ramp, row, albedo->wrapU == wem::WrapMode::Repeat,
                                                     albedo->wrapV == wem::WrapMode::Repeat),
                                            {tx::TextureKind::Diffuse, tx::TextureKind::AlphaMask, true});
                    made.emplace(key, index);
                }
                wem::Material dyed = material;
                wem::TextureInput input = *albedo;
                input.texture = index;
                // `InitCommon`, as the glow bake: the bake restates the block.
                dyed.InitCommon().legacy()->set(wem::LegacySlot::Diffuse, input);
                const u32 own = model.addSlot(model.materialSlots[slot] + " dye " + std::to_string(dye));
                for (wem::ProfileMaterialSet& each : model.profileSets) {
                    each.resizeBindings(model.materialSlots.size());
                    each.slotBindings[own] = each.slotBindings[slot];
                }
                set->materials.push_back(std::move(dyed));
                set->slotBindings[own].byLook[set->defaultLook] = static_cast<u32>(set->materials.size() - 1);
                dyedSlot.emplace(std::pair<u32, i64>{slot, dye}, own);
                section.materialSlot = own;
            }
        }
    }
}

void BakeD3FacingRim(wem::Document& document, io::IContentProvider* provider,
                     std::map<u32, BakedTexture>& baked, wem::Diagnostics& diagnostics) {
    if (provider == nullptr)
        return;
    namespace geom = wem::geom;
    // (one-colour texture, fade in the alpha, power) -> its ramp.
    std::map<std::tuple<u32, bool, f32>, u32> made;
    for (wem::Model& model : document.models) {
        // The materials a slot draws, by (set, material): the look each set
        // writes, the others being dropped.
        const auto bound = [&](u32 slot) {
            std::vector<std::pair<std::size_t, u32>> out;
            for (std::size_t s = 0; s < model.profileSets.size(); ++s) {
                const wem::ProfileMaterialSet& set = model.profileSets[s];
                if (slot < set.slotBindings.size() && set.slotBindings[slot].bound(set.defaultLook))
                    out.push_back({s, set.slotBindings[slot].byLook[set.defaultLook]});
            }
            return out;
        };
        std::set<std::pair<std::size_t, u32>> drawn;
        for (const wem::Mesh& mesh : model.meshes)
            for (const wem::MeshSection& section : mesh.sections)
                for (const auto& key : bound(section.materialSlot))
                    drawn.insert(key);

        // What each drawn material that can bake would bake.
        struct Rim {
            u32 texture = 0;
            std::array<u8, 4> colour{};
            bool inAlpha = true;
            f32 power = 2.0f;
            u32 uvSet = 0;
        };
        std::map<std::pair<std::size_t, u32>, Rim> rims;
        for (const auto& key : drawn) {
            if (key.second >= model.profileSets[key.first].materials.size())
                continue;
            wem::Material& material = model.profileSets[key.first].materials[key.second];
            const wem::native::D3Material* d3 = D3NativeOf(material);
            const wem::CommonMaterial& common = material.Common();
            const bool adds = common.blend == wem::BlendMode::Additive || common.blend == wem::BlendMode::AdditiveAlpha;
            const std::optional<f32> power = d3 != nullptr ? SilhouettePower(*d3) : std::nullopt;
            if (!adds || !power)
                continue;
            const wem::TextureInput* input = SoleTexture(material.InitCommon());
            const std::optional<tx::Texture> image = input != nullptr && input->texture < document.textures.size()
                                                         ? DecodeRgba8(*provider, document.textures[input->texture])
                                                         : std::nullopt;
            const std::optional<std::array<u8, 4>> colour = image ? OneColour(*image) : std::nullopt;
            if (!colour) {
                diagnostics.info(wem::DiagCode::FresnelFolded,
                                 material.name + ": it is not one texture of one colour, so its silhouette fade "
                                                 "stays the rim");
                continue;
            }
            rims[key] = {input->texture, *colour, common.blend == wem::BlendMode::AdditiveAlpha, *power, input->uvSet};
        }
        if (rims.empty())
            continue;

        // The uvs are the mesh's, so a section turns only when every material
        // its slot draws bakes the same way, and a material bakes only when
        // every section drawing it turns.
        std::set<std::pair<std::size_t, u32>> baking;
        for (const auto& [key, rim] : rims)
            baking.insert(key);
        const auto turns = [&](u32 slot, u32& uvSet) {
            const auto materials = bound(slot);
            if (materials.empty())
                return false;
            uvSet = rims.count(materials.front()) != 0 ? rims.at(materials.front()).uvSet : 0;
            return std::all_of(materials.begin(), materials.end(), [&](const auto& key) {
                return baking.count(key) != 0 && rims.at(key).uvSet == uvSet;
            });
        };
        for (bool settled = false; !settled;) {
            settled = true;
            for (const wem::Mesh& mesh : model.meshes) {
                for (const wem::MeshSection& section : mesh.sections) {
                    u32 uvSet = 0;
                    if (turns(section.materialSlot, uvSet))
                        continue;
                    for (const auto& key : bound(section.materialSlot))
                        settled = baking.erase(key) == 0 && settled;
                }
            }
        }

        for (const auto& key : baking) {
            const Rim& rim = rims.at(key);
            wem::Material& material = model.profileSets[key.first].materials[key.second];
            wem::CommonMaterial& common = material.InitCommon();
            const std::tuple<u32, bool, f32> ramp{rim.texture, rim.inAlpha, rim.power};
            auto hit = made.find(ramp);
            if (hit == made.end())
                hit = made.emplace(ramp, AddBakedTexture(document, baked,
                                                         BakeStem(document, rim.texture) + "_rim",
                                                         RimRamp(rim.colour, rim.inAlpha, rim.power),
                                                         {tx::TextureKind::Diffuse,
                                                          tx::TextureKind::TransparencyMask, true}))
                          .first;
            wem::TextureInput* input = SoleTexture(common);
            input->texture = hit->second;
            input->wrapU = wem::WrapMode::Clamp;
            input->wrapV = wem::WrapMode::Clamp;
            input->uvTransform = wem::Matrix3x2f::identity();
            // The import's rim and any scroll would both move the fade.
            std::erase_if(common.features, [](const wem::MaterialFeature& f) {
                return f.kind() == wem::FeatureKind::Fresnel || f.kind() == wem::FeatureKind::UvAnimation;
            });
            diagnostics.info(wem::DiagCode::FresnelFolded,
                             material.name + ": its actor always faces the camera, so its silhouette fade "
                                             "is baked");
        }

        // Each corner addresses the ramp at its normal's facing, the actor's X.
        for (wem::Mesh& mesh : model.meshes) {
            std::vector<std::optional<u32>> uvOf(mesh.sections.size());
            std::set<u32> uvSets;
            for (std::size_t i = 0; i < mesh.sections.size(); ++i) {
                u32 uvSet = 0;
                if (turns(mesh.sections[i].materialSlot, uvSet)) {
                    uvOf[i] = uvSet;
                    uvSets.insert(uvSet);
                }
            }
            const bool perVertex = std::any_of(uvSets.begin(), uvSets.end(), [&](u32 set) {
                return mesh.attributes.has(geom::names::uv(set), geom::Domain::Vertex);
            });
            if (uvSets.empty() || perVertex || !mesh.ensureConnectivity().ok())
                continue;
            const geom::FaceSet& faces = mesh.faceSet();
            const geom::Topology& topology = std::as_const(mesh).topology();
            const std::span<const Vector3f> normals =
                std::as_const(mesh.attributes).get<Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
            const std::span<const u32> sectionOf = std::as_const(mesh).faceSections();
            if (normals.size() != topology.halfedgeCount())
                continue;
            for (u32 set : uvSets)
                mesh.attributes.create(geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
            for (std::size_t f = 0; f < faces.faceCount(); ++f) {
                const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
                if (section >= uvOf.size() || !uvOf[section])
                    continue;
                const std::span<Vector2f> uv =
                    mesh.attributes.get<Vector2f>(geom::names::uv(*uvOf[section]), geom::Domain::Halfedge);
                geom::HalfedgeId h = topology.halfedge(geom::FaceId(static_cast<u32>(f)));
                for (u32 k = 0; k < faces.faceValence[f] && h.index() < uv.size(); ++k) {
                    const Vector3f n = normals[h.index()];
                    const f32 length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                    const f32 facing = length > 1e-6f ? std::clamp(n.x / length, 0.0f, 1.0f) : 0.0f;
                    const f32 w = static_cast<f32>(kRampWidth);
                    uv[h.index()] = Vector2f{(facing * (w - 1.0f) + 0.5f) / w, 0.5f};
                    h = topology.next(h);
                }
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

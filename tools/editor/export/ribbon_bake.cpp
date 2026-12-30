#include "ribbon_bake.h"

#include "premultiplied_bake.h"
#include "texture_bakes.h"

#include <whiteout/models/wem/model.h>

#include <algorithm>
#include <cmath>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;
using Rgba = TexelLight;

/// A picture's side: its finest layer's texels over the strip, between these.
constexpr u32 kMinSide = 8;
constexpr u32 kMaxSide = 512;
/// The offset pairs a representative is chosen from, and the grid they are judged on.
constexpr u32 kCandidates = 32;
constexpr u32 kProbeU = 32;
constexpr u32 kProbeV = 8;
/// The client's gain on the product of three textures.
constexpr f32 kProductGain = 4.0f;

struct Layer {
    const tx::Texture* map = nullptr;
    Vector2f scale{1, 1};
    Vector2f offset{0, 0};
    bool wraps = true;
};

f32 Halton(u32 index, u32 base) {
    f32 result = 0.0f;
    f32 fraction = 1.0f / static_cast<f32>(base);
    for (; index > 0; index /= base, fraction /= static_cast<f32>(base))
        result += fraction * static_cast<f32>(index % base);
    return result;
}

/// The strip's texel at @p uv times @p tint, unclamped.
Rgba Product(const std::vector<Layer>& layers, Vector2f uv, const Rgba& tint) {
    Rgba out = tint;
    for (const Layer& layer : layers) {
        const Vector2f at{uv.x * layer.scale.x + layer.offset.x, uv.y * layer.scale.y + layer.offset.y};
        const Rgba texel = SampleBilinear(*layer.map, at, layer.wraps, layer.wraps);
        for (usize c = 0; c < 4; ++c)
            out[c] *= texel[c];
    }
    if (layers.size() > 1)
        for (f32& c : out)
            c *= kProductGain;
    return out;
}

/// The client has three blends for a ribbon: 2 is alpha, 4 adds by its alpha,
/// and it draws every other as 7.
bool Premultiplied(u32 blend) {
    return blend != 2 && blend != 4;
}

/// @p texel as what it adds to the scene (rgb) and hides of it (a).
Rgba Light(const Rgba& texel, u32 blend) {
    const f32 a = std::clamp(texel[3], 0.0f, 1.0f);
    if (blend == 4)
        return {texel[0] * texel[3], texel[1] * texel[3], texel[2] * texel[3], 0.0f};
    if (Premultiplied(blend))
        return {texel[0], texel[1], texel[2], a};
    return {std::min(texel[0], 1.0f) * a, std::min(texel[1], 1.0f) * a, std::min(texel[2], 1.0f) * a, a};
}

/// Of the offsets the client may draw, the pair whose light is nearest the mean of all.
void Settle(std::vector<Layer>& layers, u32 blend, const Rgba& tint) {
    std::array<std::array<f32, 4>, kCandidates> offsets{};
    std::array<f32, kCandidates> light{};
    f32 mean = 0.0f;
    const auto apply = [&](const std::array<f32, 4>& o) {
        layers[1].offset = {o[0], o[1]};
        layers[2].offset = {o[2], o[3]};
    };
    for (u32 k = 0; k < kCandidates; ++k) {
        offsets[k] = {Halton(k + 1, 2), Halton(k + 1, 3), Halton(k + 1, 5), Halton(k + 1, 7)};
        apply(offsets[k]);
        for (u32 y = 0; y < kProbeV; ++y)
            for (u32 x = 0; x < kProbeU; ++x) {
                const Rgba seen = Light(Product(layers, {(static_cast<f32>(x) + 0.5f) / kProbeU,
                                                         (static_cast<f32>(y) + 0.5f) / kProbeV},
                                                tint),
                                        blend);
                light[k] += std::min(seen[0], 1.0f) + std::min(seen[1], 1.0f) + std::min(seen[2], 1.0f) + seen[3];
            }
        mean += light[k] / kCandidates;
    }
    u32 best = 0;
    for (u32 k = 1; k < kCandidates; ++k)
        if (std::abs(light[k] - mean) < std::abs(light[best] - mean))
            best = k;
    apply(offsets[best]);
}

u32 Side(f32 texels) {
    u32 side = kMinSide;
    while (side < kMaxSide && static_cast<f32>(side) < texels)
        side *= 2;
    return side;
}

bool ThreeTextures(const wem::M2RibbonEmitterPayload& ribbon) {
    return ribbon.texture2 != wem::kInvalidIndex && ribbon.texture3 != wem::kInvalidIndex;
}

bool ShortLived(const wem::M2RibbonEmitterPayload& ribbon) {
    return ribbon.lifetime > 0.0f && ribbon.lifetime < kWc3RibbonLife && ribbon.rows * ribbon.columns <= 1;
}

} // namespace

bool RibbonNeedsPicture(const wem::M2RibbonEmitterPayload& ribbon) {
    return ThreeTextures(ribbon) || Premultiplied(ribbon.blend) || ShortLived(ribbon);
}

std::optional<RibbonPicture> BakeWowRibbon(const wem::M2RibbonEmitterPayload& ribbon,
                                           const std::array<const tx::Texture*, 3>& maps,
                                           const std::array<f32, 4>& own, bool linear) {
    const std::array<Vector2f, 3> scales = {ribbon.textureScale, ribbon.texture2Scale, ribbon.texture3Scale};
    std::vector<Layer> layers;
    for (usize k = 0; k < maps.size(); ++k)
        if (maps[k] != nullptr)
            layers.push_back({maps[k], scales[k], {0, 0}, true});
    if (maps[0] == nullptr || layers.size() == 2)
        return std::nullopt;
    // The client clamps the first layer unless a transform moves it.
    layers[0].wraps = scales[0].x != 1.0f || scales[0].y != 1.0f;
    // The client multiplies the colour of a premultiplied ribbon by its alpha.
    Rgba tint = own;
    if (Premultiplied(ribbon.blend))
        for (usize c = 0; c < 3; ++c)
            tint[c] *= own[3];
    if (layers.size() > 1)
        Settle(layers, ribbon.blend, tint);

    // An edge that dies sooner than `RIBB` lets it: the strip on the part of
    // the picture it lives through, and nothing after.
    const f32 lived = ShortLived(ribbon) ? ribbon.lifetime / kWc3RibbonLife : 1.0f;
    f32 across = 0.0f;
    f32 along = 0.0f;
    for (const Layer& layer : layers) {
        along = std::max(along, static_cast<f32>(layer.map->width()) * std::abs(layer.scale.x) / lived);
        across = std::max(across, static_cast<f32>(layer.map->height()) * std::abs(layer.scale.y));
    }
    const u32 w = Side(along);
    const u32 h = Side(across);
    std::vector<Rgba> level(static_cast<usize>(w) * h);
    BlendVote vote;
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(w) / lived;
            if (u >= 1.0f)
                continue;
            const Rgba light = Light(Product(layers, {u, (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h)}, tint),
                                     ribbon.blend);
            level[static_cast<usize>(y) * w + x] = light;
            vote.count(light);
        }

    RibbonPicture out;
    out.lifetime = lived < 1.0f ? kWc3RibbonLife : ribbon.lifetime;
    out.blend = ribbon.blend;
    const bool over = Premultiplied(ribbon.blend) && !vote.adds();
    if (Premultiplied(ribbon.blend))
        out.blend = StraightBlend(vote.adds());
    if (over && linear)
        out.glow = vote.glow();
    out.pixels = LightPicture(std::move(level), w, h, out.blend == 4, over && linear);
    return out;
}

void BakeWowRibbons(wem::Document& document, io::IContentProvider* provider, const MdxExportOptions& options,
                    std::map<u32, BakedTexture>& baked, wem::Diagnostics& diagnostics) {
    if (provider == nullptr || options.effectCards == EffectCardBake::Off)
        return;
    std::map<u32, std::optional<tx::Texture>> decoded;
    const auto map = [&](u32 index) -> const tx::Texture* {
        if (index >= document.textures.size())
            return nullptr;
        const auto [it, fresh] = decoded.try_emplace(index);
        if (fresh)
            it->second = DecodeRgba8(*provider, document.textures[index]);
        return it->second ? &*it->second : nullptr;
    };
    struct Made {
        u32 texture = wem::kInvalidIndex;
        u32 blend = 2;
        f32 lifetime = 0;
    };
    using Key = std::tuple<u32, u32, u32, u32, f32, std::array<f32, 6>, Rgba>;
    std::map<Key, Made> made;
    u32 products = 0;
    u32 lives = 0;
    const std::string stem = document.name.empty() ? std::string("ribbon") : document.name;
    for (u32 m = 0; m < static_cast<u32>(document.models.size()); ++m) {
        wem::Model& model = document.models[m];
        for (u32 n = 0; n < static_cast<u32>(model.nodes.nodes.size()); ++n) {
            wem::Node& node = model.nodes.nodes[n];
            if (node.kind != wem::NodeKind::M2RibbonEmitter || node.removed)
                continue;
            auto& ribbon = std::get<wem::M2RibbonEmitterPayload>(node.payload);
            if (!RibbonNeedsPicture(ribbon))
                continue;
            const bool three = ThreeTextures(ribbon);
            const bool brief = ShortLived(ribbon);
            const f32 most = three ? kProductGain : 1.0f;
            const TintFold fold = FoldTint(
                document, m,
                [&](const wem::TrackTarget& target) {
                    return target.kind == wem::TrackTarget::Kind::Node && target.node == n;
                },
                {most, most, most, most});
            const Key key{ribbon.texture,
                          three ? ribbon.texture2 : wem::kInvalidIndex,
                          three ? ribbon.texture3 : wem::kInvalidIndex,
                          ribbon.blend,
                          brief ? ribbon.lifetime : 0.0f,
                          {ribbon.textureScale.x, ribbon.textureScale.y, ribbon.texture2Scale.x,
                           ribbon.texture2Scale.y, ribbon.texture3Scale.x, ribbon.texture3Scale.y},
                          fold.tint};
            auto hit = made.find(key);
            if (hit == made.end()) {
                std::optional<RibbonPicture> picture;
                const std::array<const tx::Texture*, 3> maps = {map(ribbon.texture),
                                                                three ? map(ribbon.texture2) : nullptr,
                                                                three ? map(ribbon.texture3) : nullptr};
                if (!three || (maps[1] != nullptr && maps[2] != nullptr))
                    picture = BakeWowRibbon(ribbon, maps, fold.tint, wem::IsWc3Hd(options.profile));
                if (!picture) {
                    diagnostics.info(wem::DiagCode::LossyKindConversion,
                                     "ribbon emitter '" + node.name + "' was not baked: a texture did not decode");
                    continue;
                }
                Made entry;
                entry.blend = picture->blend;
                entry.lifetime = picture->lifetime;
                entry.texture = AddBakedTexture(
                    document, baked, stem + "_" + node.name,
                    BakedTexture::WithAuthoredChain(std::move(picture->pixels), tx::PixelFormat::BC3));
                baked.at(entry.texture).glow = picture->glow;
                hit = made.emplace(key, entry).first;
            }
            ApplyFold(document, m, fold);
            products += three;
            lives += brief;
            ribbon.texture = hit->second.texture;
            ribbon.texture2 = ribbon.texture3 = wem::kInvalidIndex;
            ribbon.textureScale = ribbon.texture2Scale = ribbon.texture3Scale = {1, 1};
            ribbon.blend = hit->second.blend;
            if (brief)
                ribbon.lifetime = hit->second.lifetime;
        }
    }
    if (products > 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(products) + " ribbon(s): three textures baked into one still picture");
    if (lives > 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(lives) + " ribbon(s) that fade in under a quarter of a second, the least "
                                                 "Warcraft III's live: their picture ends where their life does");
}

} // namespace whiteout::flakes

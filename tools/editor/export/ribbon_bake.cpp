#include "ribbon_bake.h"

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
using Rgba = std::array<f32, 4>;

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

/// The strip's texel at @p uv, unclamped.
Rgba Product(const std::vector<Layer>& layers, Vector2f uv) {
    Rgba out{1, 1, 1, 1};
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

/// Blends that add what they draw: 4 by its alpha, 3 whole.
bool Adds(u32 blend) {
    return blend == 3 || blend == 4;
}

/// Blends a texel can leave the scene alone under.
bool CanBeClear(u32 blend) {
    return blend == 1 || blend == 2 || blend == 7 || Adds(blend);
}

/// @p texel as what it adds to the scene (rgb) and hides of it (a).
Rgba Light(const Rgba& texel, u32 blend) {
    const f32 a = std::clamp(texel[3], 0.0f, 1.0f);
    if (blend == 3)
        return {texel[0], texel[1], texel[2], 0.0f};
    if (blend == 4)
        return {texel[0] * texel[3], texel[1] * texel[3], texel[2] * texel[3], 0.0f};
    if (blend == 7)
        return {texel[0], texel[1], texel[2], a};
    return {std::min(texel[0], 1.0f) * a, std::min(texel[1], 1.0f) * a, std::min(texel[2], 1.0f) * a, a};
}

f32 Brightest(const Rgba& v) {
    return std::max({v[0], v[1], v[2]});
}

/// @p lights as straight-alpha texels. A texel's alpha is what it hides, or
/// how bright it is where that is more: a glow keeps its colour and its light.
/// A clear one takes the picture's mean colour, which a filter blends in.
void Encode(const std::vector<Rgba>& lights, bool adds, std::span<u8> texels) {
    const auto alphaOf = [adds](const Rgba& light) {
        return std::clamp(adds ? Brightest(light) : std::max(light[3], Brightest(light)), 0.0f, 1.0f);
    };
    const auto byte = [](f32 v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    Rgba sum{};
    for (const Rgba& light : lights) {
        for (usize c = 0; c < 3; ++c)
            sum[c] += light[c];
        sum[3] += alphaOf(light);
    }
    for (usize p = 0; p < lights.size() && p * 4 + 3 < texels.size(); ++p) {
        const f32 alpha = alphaOf(lights[p]);
        const Rgba& hue = alpha * 255.0f < 0.5f ? sum : lights[p];
        const f32 over = std::max(alpha * 255.0f < 0.5f ? sum[3] : alpha, 1e-6f);
        for (usize c = 0; c < 3; ++c)
            texels[p * 4 + c] = byte(hue[c] / over);
        texels[p * 4 + 3] = byte(alpha);
    }
}

/// Of the offsets the client may draw, the pair whose light is nearest the mean of all.
void Settle(std::vector<Layer>& layers, u32 blend) {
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
                                                         (static_cast<f32>(y) + 0.5f) / kProbeV}),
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
    return ribbon.lifetime > 0.0f && ribbon.lifetime < kWc3RibbonLife && CanBeClear(ribbon.blend) &&
           ribbon.rows * ribbon.columns <= 1;
}

} // namespace

bool RibbonNeedsPicture(const wem::M2RibbonEmitterPayload& ribbon) {
    return ThreeTextures(ribbon) || ribbon.blend == 7 || ShortLived(ribbon);
}

std::optional<RibbonPicture> BakeWowRibbon(const wem::M2RibbonEmitterPayload& ribbon,
                                           const std::array<const tx::Texture*, 3>& maps) {
    const std::array<Vector2f, 3> scales = {ribbon.textureScale, ribbon.texture2Scale, ribbon.texture3Scale};
    std::vector<Layer> layers;
    for (usize k = 0; k < maps.size(); ++k)
        if (maps[k] != nullptr)
            layers.push_back({maps[k], scales[k], {0, 0}, true});
    if (maps[0] == nullptr || layers.size() == 2)
        return std::nullopt;
    // The client clamps the first layer unless a transform moves it.
    layers[0].wraps = scales[0].x != 1.0f || scales[0].y != 1.0f;
    if (layers.size() > 1)
        Settle(layers, ribbon.blend);

    // An edge that dies sooner than `RIBB` lets it: the strip on the part of
    // the picture it lives through, and nothing after.
    const f32 lived = ShortLived(ribbon) ? ribbon.lifetime / kWc3RibbonLife : 1.0f;
    f32 across = 0.0f;
    f32 along = 0.0f;
    for (const Layer& layer : layers) {
        along = std::max(along, static_cast<f32>(layer.map->width()) * std::abs(layer.scale.x) / lived);
        across = std::max(across, static_cast<f32>(layer.map->height()) * std::abs(layer.scale.y));
    }
    u32 w = Side(along);
    u32 h = Side(across);
    std::vector<Rgba> level(static_cast<usize>(w) * h);
    f64 hidden = 0.0;
    f64 hiddenByGlow = 0.0;
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(w) / lived;
            if (u >= 1.0f)
                continue;
            const Rgba light = Light(Product(layers, {u, (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h)}),
                                     ribbon.blend);
            level[static_cast<usize>(y) * w + x] = light;
            hidden += light[3];
            hiddenByGlow += std::max(std::min(Brightest(light), 1.0f) - light[3], 0.0f);
        }

    RibbonPicture out;
    out.lifetime = lived < 1.0f ? kWc3RibbonLife : ribbon.lifetime;
    out.blend = ribbon.blend;
    // A premultiplied strip is drawn as whichever of the two shows less wrong:
    // blended, its glow hides the scene; added, its body does not.
    if (ribbon.blend == 7)
        out.blend = hidden < hiddenByGlow ? 4u : 2u;
    const bool adds = Adds(out.blend);
    out.pixels = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h);
    for (u32 l = 0; l < out.pixels.mipCount(); ++l) {
        if (l > 0) {
            const u32 nw = std::max(w / 2, 1u);
            const u32 nh = std::max(h / 2, 1u);
            std::vector<Rgba> next(static_cast<usize>(nw) * nh);
            for (u32 y = 0; y < nh; ++y)
                for (u32 x = 0; x < nw; ++x)
                    for (const auto& [dx, dy] : {std::pair{0u, 0u}, {1u, 0u}, {0u, 1u}, {1u, 1u}}) {
                        const Rgba& from = level[static_cast<usize>(std::min(y * 2 + dy, h - 1)) * w +
                                                 std::min(x * 2 + dx, w - 1)];
                        for (usize c = 0; c < 4; ++c)
                            next[static_cast<usize>(y) * nw + x][c] += from[c] * 0.25f;
                    }
            level = std::move(next);
            w = nw;
            h = nh;
        }
        Encode(level, adds, out.pixels.mipData(l));
    }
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
    using Key = std::tuple<u32, u32, u32, u32, f32, std::array<f32, 6>>;
    std::map<Key, Made> made;
    u32 products = 0;
    u32 lives = 0;
    const std::string stem = document.name.empty() ? std::string("ribbon") : document.name;
    for (wem::Model& model : document.models) {
        for (wem::Node& node : model.nodes.nodes) {
            if (node.kind != wem::NodeKind::M2RibbonEmitter || node.removed)
                continue;
            auto& ribbon = std::get<wem::M2RibbonEmitterPayload>(node.payload);
            if (!RibbonNeedsPicture(ribbon))
                continue;
            const bool three = ThreeTextures(ribbon);
            const bool brief = ShortLived(ribbon);
            const Key key{ribbon.texture,
                          three ? ribbon.texture2 : wem::kInvalidIndex,
                          three ? ribbon.texture3 : wem::kInvalidIndex,
                          ribbon.blend,
                          brief ? ribbon.lifetime : 0.0f,
                          {ribbon.textureScale.x, ribbon.textureScale.y, ribbon.texture2Scale.x,
                           ribbon.texture2Scale.y, ribbon.texture3Scale.x, ribbon.texture3Scale.y}};
            auto hit = made.find(key);
            if (hit == made.end()) {
                std::optional<RibbonPicture> picture;
                const std::array<const tx::Texture*, 3> maps = {map(ribbon.texture),
                                                                three ? map(ribbon.texture2) : nullptr,
                                                                three ? map(ribbon.texture3) : nullptr};
                if (!three || (maps[1] != nullptr && maps[2] != nullptr))
                    picture = BakeWowRibbon(ribbon, maps);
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
                hit = made.emplace(key, entry).first;
            }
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

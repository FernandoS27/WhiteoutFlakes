#include "premultiplied_bake.h"

#include "color_math.h"
#include "texture_bakes.h"

#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/model.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

constexpr u32 kPremultiplied = 7;

void Encode(const std::vector<TexelLight>& lights, bool adds, bool linear, std::span<u8> texels) {
    const auto straight = [&](const TexelLight& light) -> TexelLight {
        if (linear && !adds)
            return OverLinear(light);
        const f32 alpha = StraightAlpha(light, adds);
        const f32 over = std::max(alpha, 1e-6f);
        return {light[0] / over, light[1] / over, light[2] / over, alpha};
    };
    TexelLight sum{};
    for (const TexelLight& light : lights) {
        const TexelLight texel = straight(light);
        for (usize c = 0; c < 3; ++c)
            sum[c] += texel[c] * texel[3];
        sum[3] += texel[3];
    }
    for (usize p = 0; p < lights.size() && p * 4 + 3 < texels.size(); ++p) {
        const TexelLight texel = straight(lights[p]);
        const bool clear = texel[3] * 255.0f < 0.5f;
        for (usize c = 0; c < 3; ++c)
            texels[p * 4 + c] =
                color::UnitToByte(clear ? sum[c] / std::max(sum[3], 1e-6f) : texel[c]);
        texels[p * 4 + 3] = color::UnitToByte(texel[3]);
    }
}

/// The mean over 0..1 of a curve of @p values at @p times, held at its ends.
template <class T, class Add>
void Integrate(const std::vector<f32>& times, const std::vector<T>& values, Add&& add) {
    const usize n = std::min(times.size(), values.size());
    if (n == 0)
        return;
    add(values.front(), std::clamp(times.front(), 0.0f, 1.0f));
    for (usize k = 1; k < n; ++k) {
        const f32 half = std::max(times[k] - times[k - 1], 0.0f) * 0.5f;
        add(values[k - 1], half);
        add(values[k], half);
    }
    add(values[n - 1], std::max(1.0f - times[n - 1], 0.0f));
}

/// The stage whose texture is all @p body draws, or nothing.
wem::CombinerStage* SoleTexture(wem::CombinersBody& body) {
    wem::CombinerStage* sole = nullptr;
    for (wem::CombinerStage& stage : body.stages) {
        if (stage.rgb == wem::CombinerOp::Pass && stage.alpha == wem::CombinerOp::Pass)
            continue;
        if (sole != nullptr || !stage.input.hasTexture())
            return nullptr;
        sole = &stage;
    }
    return sole;
}

} // namespace

f32 Brightest(const TexelLight& light) {
    return std::max({light[0], light[1], light[2]});
}

f32 StraightAlpha(const TexelLight& light, bool adds) {
    return std::clamp(adds ? Brightest(light) : std::max(light[3], Brightest(light)), 0.0f, 1.0f);
}

f32 OverLinearPower(f32 hides) {
    return color::kAddedLightPower +
           (kCoverPower - color::kAddedLightPower) * std::clamp(hides, 0.0f, 1.0f);
}

TexelLight OverLinear(const TexelLight& light) {
    const f32 hides = std::clamp(light[3], 0.0f, 1.0f);
    const f32 power = OverLinearPower(hides);
    TexelLight out{};
    for (usize c = 0; c < 3; ++c)
        out[c] = std::pow(std::clamp(light[c], 0.0f, 1.0f), power);
    out[3] = std::max(hides, Brightest(out));
    for (usize c = 0; c < 3 && out[3] > 0.0f; ++c)
        out[c] = color::LinearToSrgb(out[c] / out[3]);
    return out;
}

void BlendVote::count(const TexelLight& light) {
    this->light += std::min(Brightest(light), 1.0f);
    hidden += light[3];
    hiddenByGlow += std::max(std::min(Brightest(light), 1.0f) - light[3], 0.0f);
}

tx::Texture LightPicture(std::vector<TexelLight> level, u32 w, u32 h, bool adds, bool linear) {
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h);
    for (u32 l = 0; l < out.mipCount(); ++l) {
        if (l > 0) {
            const u32 nw = std::max(w / 2, 1u);
            const u32 nh = std::max(h / 2, 1u);
            std::vector<TexelLight> next(static_cast<usize>(nw) * nh);
            for (u32 y = 0; y < nh; ++y)
                for (u32 x = 0; x < nw; ++x)
                    for (const auto& [dx, dy] : {std::pair{0u, 0u}, {1u, 0u}, {0u, 1u}, {1u, 1u}}) {
                        const TexelLight& from = level[static_cast<usize>(std::min(y * 2 + dy, h - 1)) * w +
                                                       std::min(x * 2 + dx, w - 1)];
                        for (usize c = 0; c < 4; ++c)
                            next[static_cast<usize>(y) * nw + x][c] += from[c] * 0.25f;
                    }
            level = std::move(next);
            w = nw;
            h = nh;
        }
        Encode(level, adds, linear, out.mipData(l));
    }
    return out;
}

TexelLight MeanVertexColour(const wem::M2ParticleEmitterPayload& emitter) {
    TexelLight mean{};
    Integrate(emitter.colorTimes, emitter.colors, [&](const Vector3f& v, f32 w) {
        mean[0] += v.x * w;
        mean[1] += v.y * w;
        mean[2] += v.z * w;
    });
    Integrate(emitter.alphaTimes, emitter.alphas, [&](f32 v, f32 w) { mean[3] += v * w; });
    if (emitter.colors.empty())
        mean[0] = mean[1] = mean[2] = 1.0f;
    if (emitter.alphas.empty())
        mean[3] = 1.0f;
    return mean;
}

void DrawStraight(wem::M2ParticleEmitterPayload& emitter, bool adds) {
    emitter.blend = StraightBlend(adds);
    if (adds)
        std::fill(emitter.alphas.begin(), emitter.alphas.end(), 1.0f);
}

void BakePremultiplied(wem::Document& document, io::IContentProvider* provider, const MdxExportOptions& options,
                       bool particles, std::map<u32, BakedTexture>& baked, wem::Diagnostics& diagnostics) {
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
    /// How a texture's alpha counts: not at all, as it is, or twice.
    using Reading = std::pair<u32, f32>;
    const auto lightAt = [](std::span<const u8> px, usize p, f32 alphaGain) {
        return TexelLight{px[p * 4] / 255.0f, px[p * 4 + 1] / 255.0f, px[p * 4 + 2] / 255.0f,
                          alphaGain > 0.0f ? std::min(px[p * 4 + 3] / 255.0f * alphaGain, 1.0f) : 1.0f};
    };
    const auto vote = [&](const tx::Texture& image, f32 alphaGain, const TexelLight& tint) {
        BlendVote out;
        const std::span<const u8> px = image.mipData(0);
        for (usize p = 0; p < px.size() / 4; ++p) {
            TexelLight light = lightAt(px, p, alphaGain);
            for (usize c = 0; c < 4; ++c)
                light[c] *= tint[c];
            out.count(light);
        }
        return out;
    };
    const auto suffixed = [&](u32 texture, bool adds) {
        return BakeStem(document, texture) + (adds ? "_add" : "_over");
    };
    std::map<std::tuple<Reading, bool, bool>, u32> made;
    const auto restated = [&](u32 texture, const tx::Texture& image, f32 alphaGain, bool adds,
                              bool linear) {
        const auto [it, fresh] =
            made.try_emplace({Reading{texture, alphaGain}, adds, linear}, wem::kInvalidIndex);
        if (fresh) {
            const std::span<const u8> px = image.mipData(0);
            std::vector<TexelLight> level(px.size() / 4);
            for (usize p = 0; p < level.size(); ++p)
                level[p] = lightAt(px, p, alphaGain);
            it->second = AddBakedTexture(
                document, baked, suffixed(texture, adds),
                BakedTexture::WithAuthoredChain(
                    LightPicture(std::move(level), image.width(), image.height(), adds, linear),
                    tx::PixelFormat::BC3));
        }
        return it->second;
    };

    // What a Reforged file draws is laid over linear light.
    const bool linear = wem::IsWc3Hd(options.profile);
    u32 materials[2] = {0, 0};
    u32 emitters[2] = {0, 0};
    u32 unread = 0;
    for (wem::Model& model : document.models) {
        if (wem::ProfileMaterialSet* set = model.setFor(document.defaultProfile)) {
            for (wem::Material& material : set->materials) {
                const wem::CombinersBody* body = material.Common().combiners();
                if (material.Common().blend != wem::BlendMode::BlendAdd || body == nullptr)
                    continue;
                wem::CombinersBody probe = *body;
                const wem::CombinerStage* stage = SoleTexture(probe);
                if (stage == nullptr)
                    continue;
                const u32 texture = stage->input.texture;
                const tx::Texture* image = map(texture);
                if (image == nullptr) {
                    ++unread;
                    continue;
                }
                const f32 gain = stage->alpha == wem::CombinerOp::Pass    ? 0.0f
                                 : stage->alpha == wem::CombinerOp::Mod2x ? 2.0f
                                                                          : 1.0f;
                const BlendVote votes = vote(*image, gain, {1, 1, 1, 1});
                const bool adds = votes.adds();
                const u32 to = restated(texture, *image, gain, adds, linear);
                if (linear && !adds)
                    baked.at(to).glow = votes.glow();
                wem::CommonMaterial& common = material.MutableCommon();
                wem::CombinerStage& written = *SoleTexture(*common.combiners());
                written.input.texture = to;
                written.alpha = wem::CombinerOp::Mod;
                common.blend = adds ? wem::BlendMode::AdditiveAlpha : wem::BlendMode::AlphaBlend;
                ++materials[adds];
            }
        }
        for (wem::Node& node : model.nodes.nodes) {
            if (!particles || node.kind != wem::NodeKind::M2ParticleEmitter || node.removed)
                continue;
            auto& emitter = std::get<wem::M2ParticleEmitterPayload>(node.payload);
            if (emitter.blend != kPremultiplied ||
                (emitter.flags & static_cast<u32>(::whiteout::m2::ParticleFlag::MultiTexture)) != 0)
                continue;
            const tx::Texture* image = map(emitter.texture);
            if (image == nullptr) {
                ++unread;
                continue;
            }
            const bool adds = vote(*image, 1.0f, MeanVertexColour(emitter)).adds();
            const BlendVote votes = vote(*image, 1.0f, {1, 1, 1, 1});
            emitter.texture = restated(emitter.texture, *image, 1.0f, adds, linear);
            if (linear && !adds)
                baked.at(emitter.texture).glow = votes.glow();
            DrawStraight(emitter, adds);
            ++emitters[adds];
        }
    }
    const auto tell = [&](const u32 (&count)[2], const char* what) {
        if (count[0] + count[1] > 0)
            diagnostics.info(wem::DiagCode::LossyKindConversion,
                             std::to_string(count[0] + count[1]) + what + " with blend 7, which Warcraft III has not: " +
                                 std::to_string(count[1]) + " drawn added and " + std::to_string(count[0]) +
                                 " blended, their light in the alpha");
    };
    tell(materials, " material(s)");
    tell(emitters, " particle emitter(s)");
    if (unread > 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(unread) + " blend 7 material(s) or emitter(s) stay added by their alpha: "
                                                  "a texture did not decode");
}

} // namespace whiteout::flakes

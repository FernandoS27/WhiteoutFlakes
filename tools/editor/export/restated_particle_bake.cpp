#include "restated_particle_bake.h"

#include "texture_bakes.h"

#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/model.h>

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;
using Flag = ::whiteout::m2::ParticleFlag;
using Light = std::array<f32, 4>; ///< Premultiplied, 0..1.

/// A texture that would lose more of its light than this stays premultiplied.
constexpr f32 kMostLost = 0.25f;
/// An alpha under this is clear: its colour is the level's.
constexpr f32 kClear = 0.5f / 255.0f;

u8 Byte(f32 v) {
    return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

std::vector<Light> LightsOf(const tx::Texture& source) {
    const std::span<const u8> px = source.mipData(0);
    std::vector<Light> out(px.size() / 4);
    for (std::size_t p = 0; p < out.size(); ++p) {
        for (std::size_t c = 0; c < 4; ++c) {
            out[p][c] = static_cast<f32>(px[p * 4 + c]) / 255.0f;
        }
    }
    return out;
}

bool CutsAlpha(const wem::M2ParticleEmitterPayload& e) {
    return std::any_of(e.alphaCutoffs.begin(), e.alphaCutoffs.end(), [](f32 c) { return c > 0.0f; });
}

/// @p source's brightness in its alpha.
tx::Texture LeavesMap(tx::Texture source) {
    const std::span<u8> px = source.mipData(0);
    for (std::size_t at = 0; at + 3 < px.size(); at += 4) {
        f32 leaves = 0.0f;
        for (std::size_t c = 0; c < 3; ++c) {
            leaves += kLeaves[c] * static_cast<f32>(px[at + c]) / 255.0f;
        }
        px[at + 3] = Byte(leaves);
    }
    return source;
}

} // namespace

StraightMap StraightAlphaMap(const tx::Texture& source) {
    StraightMap out;
    out.texture = tx::Texture::create2D(tx::PixelFormat::RGBA8, source.width(), source.height());
    std::vector<Light> level = LightsOf(source);
    f64 light = 0.0;
    f64 lost = 0.0;
    for (const Light& l : level) {
        for (std::size_t c = 0; c < 3; ++c) {
            light += l[c];
            lost += std::max(l[c] - l[3], 0.0f);
        }
    }
    out.lost = light > 0.0 ? static_cast<f32>(lost / light) : 0.0f;
    u32 w = source.width();
    u32 h = source.height();
    for (u32 l = 0; l < out.texture.mipCount(); ++l) {
        if (l > 0) {
            const u32 nw = std::max(w / 2, 1u);
            const u32 nh = std::max(h / 2, 1u);
            std::vector<Light> next(static_cast<std::size_t>(nw) * nh);
            for (u32 y = 0; y < nh; ++y) {
                for (u32 x = 0; x < nw; ++x) {
                    for (u32 k = 0; k < 4; ++k) {
                        const u32 sx = std::min(x * 2 + k % 2, w - 1);
                        const u32 sy = std::min(y * 2 + k / 2, h - 1);
                        const Light& from = level[static_cast<std::size_t>(sy) * w + sx];
                        for (std::size_t c = 0; c < 4; ++c) {
                            next[static_cast<std::size_t>(y) * nw + x][c] += 0.25f * from[c];
                        }
                    }
                }
            }
            level = std::move(next);
            w = nw;
            h = nh;
        }
        Light sum{};
        for (const Light& t : level) {
            for (std::size_t c = 0; c < 4; ++c) {
                sum[c] += t[c];
            }
        }
        const std::span<u8> dst = out.texture.mipData(l);
        for (std::size_t p = 0; p < level.size() && p * 4 + 3 < dst.size(); ++p) {
            const Light& hue = level[p][3] < kClear ? sum : level[p];
            const f32 over = std::max(hue[3], 1e-6f);
            for (std::size_t c = 0; c < 3; ++c) {
                dst[p * 4 + c] = Byte(hue[c] / over);
            }
            dst[p * 4 + 3] = Byte(level[p][3]);
        }
    }
    return out;
}

void BakeRestatedParticles(wem::Document& document, io::IContentProvider* provider,
                           std::map<u32, BakedTexture>& baked, wem::Diagnostics& diagnostics) {
    if (provider == nullptr) {
        return;
    }
    const std::string stem = document.name.empty() ? std::string("particle") : document.name;
    std::map<std::pair<u32, bool>, std::optional<u32>> made; // source texture, whether it darkens
    u32 straight = 0;
    u32 darkens = 0;
    for (wem::Model& model : document.models) {
        for (wem::Node& node : model.nodes.nodes) {
            if (node.kind != wem::NodeKind::M2ParticleEmitter || node.removed) {
                continue;
            }
            auto& e = std::get<wem::M2ParticleEmitterPayload>(node.payload);
            const u32 others = static_cast<u32>(Flag::MultiTexture) | static_cast<u32>(Flag::Refraction);
            const bool multiplies = e.blend == 5 || e.blend == 6;
            if ((e.flags & others) != 0 || e.texture >= document.textures.size() ||
                !(multiplies || (e.blend == 7 && CutsAlpha(e)))) {
                continue;
            }
            auto [it, fresh] = made.try_emplace({e.texture, multiplies});
            if (fresh) {
                std::optional<tx::Texture> source = DecodeRgba8(*provider, document.textures[e.texture]);
                if (source && multiplies) {
                    it->second = AddBakedTexture(
                        document, baked, stem + "_" + node.name + "_dark",
                        BakedTexture::BoxFiltered(LeavesMap(std::move(*source)), tx::PixelFormat::BC3));
                    ++darkens;
                } else if (source) {
                    StraightMap map = StraightAlphaMap(*source);
                    if (map.lost <= kMostLost) {
                        it->second = AddBakedTexture(
                            document, baked, stem + "_" + node.name + "_straight",
                            BakedTexture::WithAuthoredChain(std::move(map.texture), tx::PixelFormat::BC3));
                        ++straight;
                    }
                }
            }
            if (!it->second) {
                continue; // As it was, which the writer says.
            }
            e.texture = *it->second;
            if (multiplies) {
                node.native.set(kM2CornDarkensNative, 1);
            } else {
                e.blend = 2;
                node.native.set(kM2CornStraightNative, 1);
            }
        }
    }
    if (straight > 0) {
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(straight) + " premultiplied particle texture(s) divided by their alpha for "
                                                    "their PopcornFX effects, whose alpha cutoff then takes the "
                                                    "colour as well; what glowed past its alpha is lost");
    }
    if (darkens > 0) {
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(darkens) + " multiplying particle texture(s) turned into how much they "
                                                   "darken, for their PopcornFX effects");
    }
}

} // namespace whiteout::flakes

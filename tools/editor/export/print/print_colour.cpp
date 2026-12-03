// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "print_colour.h"
#include "print_draft.h"

#include "../texture_bakes.h"

#include "whiteout/flakes/util/replaceable_paths.h"

#include <whiteout/models/wem/anim/mdx_uv.h>
#include <whiteout/models/wem/anim/pose.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/materials/features.h>
#include <whiteout/models/wem/model.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>
#include <variant>

namespace whiteout::flakes::print {

namespace {

namespace tx = ::whiteout::textures;
using Input = MaterialColour::Input;
using Fold = MaterialColour::Fold;
using Source = MaterialColour::Source;

/// Reforged's hue guard (`SAFE_EPS`, math/brdf.slang) and its luminance pull
/// toward a darker team colour (`HD_ML_BLEND_SMOOTH`, hd_ps_material.slang).
constexpr f32 kHueGuard = 0.001f;
constexpr f32 kTeamLuminancePull = 0.95f;

f32 ToLinear(f32 c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

f32 ToSrgb(f32 c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

Vector3f Rgb(const Vector4f& c) {
    return {c.x, c.y, c.z};
}

Vector3f Times(const Vector3f& a, const Vector3f& b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}

Vector3f Lerp(const Vector3f& a, const Vector3f& b, f32 t) {
    return a + (b - a) * t;
}

f32 Peak(const Vector3f& c) {
    return std::max({c.x, c.y, c.z});
}

/// Whether the game's shader blends in linear light (§7, "Blend space"): the
/// HD generation, and what is drawn as it. The older games fold the stored values.
bool BlendsLinear(wem::ProfileId profile) {
    return profile == wem::ProfileId::Generic || wem::IsWc3Hd(profile);
}

Vector4f MeanOf(const tx::Texture& image) {
    const std::span<const u8> px = image.mipData(0);
    const std::size_t texels = px.size() / 4;
    if (texels == 0)
        return {1.0f, 1.0f, 1.0f, 1.0f};
    f64 sum[4] = {0, 0, 0, 0};
    for (std::size_t p = 0; p < texels; ++p)
        for (std::size_t c = 0; c < 4; ++c)
            sum[c] += px[p * 4 + c];
    const auto mean = [&](std::size_t c) { return static_cast<f32>(sum[c] / (255.0 * static_cast<f64>(texels))); };
    return {mean(0), mean(1), mean(2), mean(3)};
}

std::optional<Fold> CompositeFold(wem::CompositeOp op) {
    switch (op) {
    case wem::CompositeOp::Set:
        return Fold::Set;
    case wem::CompositeOp::AlphaKey:
        return Fold::Key;
    case wem::CompositeOp::AlphaBlend:
        return Fold::Blend;
    case wem::CompositeOp::Modulate:
        return Fold::Mod;
    case wem::CompositeOp::Modulate2x:
        return Fold::Mod2x;
    default:
        return std::nullopt; // an added layer is light
    }
}

std::optional<Fold> CombinerFold(wem::CombinerOp op) {
    switch (op) {
    case wem::CombinerOp::Opaque:
        return Fold::Set;
    case wem::CombinerOp::Mod:
        return Fold::Mod;
    case wem::CombinerOp::Mod2x:
        return Fold::Mod2x;
    case wem::CombinerOp::Decal:
        return Fold::Decal;
    case wem::CombinerOp::Fade:
        return Fold::Fade;
    case wem::CombinerOp::Pass:
        return Fold::Keep;
    case wem::CombinerOp::MaskedMod:
        return Fold::MaskedMod;
    case wem::CombinerOp::MaskedMod2x:
        return Fold::MaskedMod2x;
    default:
        return std::nullopt;
    }
}

Fold CombinerAlphaFold(wem::CombinerOp op) {
    switch (op) {
    case wem::CombinerOp::Opaque:
        return Fold::Set;
    case wem::CombinerOp::Mod:
        return Fold::Mod;
    case wem::CombinerOp::Mod2x:
        return Fold::Mod2x;
    default:
        return Fold::Keep;
    }
}

/// One model's channels at the drawn moment: what the clip keys there, what a
/// global loop keys on the world clock, the channel's rest where nothing keys
/// it (a layer's fixed alpha is a rest).
class ChannelsAt {
public:
    ChannelsAt(const wem::Document& document, u32 model, const std::optional<wem::PoseAt>& pose)
        : document_(document), model_(model) {
        if (pose && pose->clip < document.clips.size() && document.clips[pose->clip].model == model) {
            clip_ = &document.clips[pose->clip];
            seconds_ = pose->seconds;
        }
        if (pose) {
            world_ = pose->worldSeconds;
            silenced_ = pose->silencedGlobals;
        }
    }

    f32 seconds() const {
        return seconds_;
    }

    /// Up to four floats, a U32 channel's number in the first; for a float
    /// type they are also the bytes of one key. Nothing when the channel has
    /// neither a rest nor keys here.
    std::optional<std::array<f32, 4>> operator()(const wem::AnimChannel& channel) const {
        std::array<f32, 4> out{0.0f, 0.0f, 0.0f, 0.0f};
        auto [track, time] = find(channel.id);
        if (track != nullptr && track->times.empty())
            track = nullptr;
        if (!channel.hasInitValue() && track == nullptr)
            return std::nullopt;
        if (channel.valueType == wem::geom::AttrType::U32) {
            u32 n = 0;
            if (channel.hasInitValue())
                std::memcpy(&n, channel.initValue.data(), sizeof(u32));
            if (track != nullptr) {
                std::size_t key = 0;
                while (key + 1 < track->times.size() && track->times[key + 1] <= time)
                    ++key;
                const std::size_t stride = wem::ValuesPerKey(track->interp) * sizeof(u32);
                if (track->values.size() >= (key + 1) * stride)
                    std::memcpy(&n, track->values.data() + key * stride, sizeof(u32));
            }
            out[0] = static_cast<f32>(n);
            return out;
        }
        const u32 components = std::min<u32>(4, wem::geom::AttrTypeComponents(channel.valueType));
        if (channel.hasInitValue())
            std::memcpy(out.data(), channel.initValue.data(),
                        std::min<std::size_t>(channel.initValue.size(), components * sizeof(f32)));
        if (track != nullptr)
            wem::SampleTrack(*track, channel.valueType, time, out.data(), components);
        return out;
    }

private:
    /// The track that plays @p id now, and the time on its clip's timeline.
    std::pair<const wem::SubTrack*, f32> find(u32 id) const {
        // A global loop's channel runs on the world clock, whatever the clip.
        // A silenced one is left out, as the animator leaves it out.
        if (world_ >= 0.0f)
            if (const wem::Clip* owner = wem::ClockOwner(document_, model_, id); owner && wem::IsGlobalLoop(*owner)) {
                const u32 index = static_cast<u32>(owner - document_.clips.data());
                if (std::find(silenced_.begin(), silenced_.end(), index) == silenced_.end())
                    return {wem::FindSubTrack(*owner, id),
                            owner->duration > 0.0f ? std::fmod(world_, owner->duration) : 0.0f};
            }
        if (clip_ == nullptr)
            return {nullptr, 0.0f};
        for (const wem::SubTrackContainer& container : clip_->containers)
            if (const wem::SubTrack* track = container.find(id))
                return {track, seconds_};
        return {nullptr, 0.0f};
    }

    const wem::Document& document_;
    u32 model_ = 0;
    const wem::Clip* clip_ = nullptr;
    f32 seconds_ = 0.0f;
    f32 world_ = -1.0f;
    std::vector<u32> silenced_;
};

using UvKeys = std::vector<std::pair<wem::Channel, Vector2f>>;

/// What a layer's channels make of it at the drawn moment.
struct LayerAt {
    f32 alpha = 1.0f;
    Vector3f colour{1.0f, 1.0f, 1.0f};
    f32 emissive = 1.0f;
    /// A flipbook's frame for each of an HD layer's texture slots.
    std::array<std::optional<u32>, wem::kLayerTextureSlots> texture;
    /// Moving UVs: the feature that moves them and its keyed components.
    const wem::UvAnimationFeature* uvMotion = nullptr;
    UvKeys uvKeys;
    f32 seconds = 0.0f;

    /// @p in as this layer draws it now: its flipbook frame, its UVs moved on.
    wem::TextureInput moved(wem::TextureInput in, u32 textureSlot = 0) const {
        if (textureSlot < texture.size() && texture[textureSlot])
            in.texture = *texture[textureSlot];
        if (uvMotion == nullptr || (!uvMotion->isConstantRate() && uvKeys.empty()))
            return in;
        std::optional<wem::mdx_uv::UvValues> values = wem::mdx_uv::FixedValues(in.uvTransform);
        if (!values)
            return in; // a shear has no turn and scale to move
        // A keyed component replaces the fixed one; a rate runs on from it.
        for (const auto& [channel, value] : uvKeys) {
            if (channel == wem::Channel::UvTranslate)
                values->translation = value;
            else if (channel == wem::Channel::UvRotate)
                values->angle = value.x;
            else if (channel == wem::Channel::UvScale)
                values->scale = value;
        }
        values->translation = values->translation + uvMotion->scrollRate * seconds;
        values->angle += uvMotion->rotateRate * seconds;
        values->scale = values->scale + uvMotion->scaleRate * seconds;
        in.uvTransform = wem::mdx_uv::MatrixOf(*values);
        return in;
    }
};

/// Each of @p material's @p layers at the drawn moment, and the whole
/// material's own channels in @p whole.
std::vector<LayerAt> LayersAt(const wem::Model& model, const wem::Material& material, wem::ProfileId profile, u32 slot,
                              u32 look, u32 layers, const ChannelsAt& channels, LayerAt& whole) {
    std::vector<LayerAt> out(layers);
    whole.seconds = channels.seconds();
    for (LayerAt& layer : out)
        layer.seconds = channels.seconds();
    std::map<u32, UvKeys> keyedUv; // by feature id
    for (const wem::AnimChannel& channel : model.animChannels.channels) {
        const wem::TrackTarget& target = channel.target;
        if (!wem::IsMaterialTarget(target.kind) || target.material.profile != profile || target.material.slot != slot ||
            target.material.look != look)
            continue;
        const std::optional<std::array<f32, 4>> value = channels(channel);
        if (!value)
            continue;
        const std::array<f32, 4>& v = *value;
        if (target.kind == wem::TrackTarget::Kind::MaterialFeature) {
            if (target.channel == wem::Channel::UvTranslate || target.channel == wem::Channel::UvRotate ||
                target.channel == wem::Channel::UvScale)
                keyedUv[target.sub].push_back(
                    {target.channel, wem::mdx_uv::DecodeKey(target.channel, channel.valueType,
                                                            reinterpret_cast<const u8*>(v.data()))});
            continue;
        }
        LayerAt* into = target.sub == wem::kWholeMaterial ? &whole : target.sub < layers ? &out[target.sub] : nullptr;
        if (into == nullptr)
            continue;
        switch (target.channel) {
        case wem::Channel::Alpha:
            into->alpha *= v[0];
            break;
        case wem::Channel::Color:
            into->colour = {v[0], v[1], v[2]};
            break;
        case wem::Channel::Emissive:
            into->emissive = v[0];
            break;
        default:
            if (const u32 texture = wem::LayerTextureSlot(target.channel); texture < wem::kLayerTextureSlots)
                into->texture[texture] = static_cast<u32>(v[0]);
            break;
        }
    }
    for (const wem::MaterialFeature& feature : material.Common().features) {
        const auto* uv = std::get_if<wem::UvAnimationFeature>(&feature.payload);
        if (uv == nullptr)
            continue;
        LayerAt* into =
            feature.layer == wem::kWholeMaterial ? &whole : feature.layer < layers ? &out[feature.layer] : nullptr;
        if (into == nullptr)
            continue;
        into->uvMotion = uv;
        if (const auto keyed = keyedUv.find(feature.id); keyed != keyedUv.end())
            into->uvKeys = keyed->second;
    }
    // What moves the whole material moves each layer that does not move itself.
    for (LayerAt& layer : out) {
        if (layer.uvMotion == nullptr) {
            layer.uvMotion = whole.uvMotion;
            layer.uvKeys = whole.uvKeys;
        }
    }
    return out;
}

/// Resolves a material's inputs to what the evaluator samples.
struct InputMaker {
    const wem::Document& document;
    const PrintColourAt& at;
    PrintTextures& textures;
    wem::Diagnostics& diagnostics;

    Input operator()(const wem::TextureInput& in, bool data) const {
        Input out;
        out.constant = in.constant;
        out.weight = in.weight;
        out.uvSet = in.uvSet;
        out.wrapU = in.wrapU != wem::WrapMode::Clamp;
        out.wrapV = in.wrapV != wem::WrapMode::Clamp;
        out.data = data;
        if (!in.uvTransform.isIdentity()) {
            for (u32 r = 0; r < 2; ++r)
                for (u32 c = 0; c < 3; ++c)
                    out.transform[r][c] = in.uvTransform.m[r][c];
            out.transformed = true;
        }
        if (!in.hasTexture())
            return out;
        const tx::Texture* image = nullptr;
        std::string name = "texture " + std::to_string(in.texture);
        if (in.texture < document.textures.size()) {
            const wem::TextureRef& ref = document.textures[in.texture];
            if (!ref.path.empty())
                name = ref.path;
            if (ref.replaceableId != 0 && wem::GameOf(at.profile) == wem::Game::Warcraft) {
                // Replaceable 1 is the team colour, 2 the team glow: a light.
                if (ref.replaceableId == 1) {
                    out.source = Source::Team;
                    return out;
                }
                if (ref.replaceableId == 2) {
                    out.source = Source::Light;
                    return out;
                }
                const char* path = ReplaceableCanonicalPath(static_cast<i32>(ref.replaceableId));
                if (path != nullptr && *path != '\0') {
                    image = textures.byPath(path);
                    name = path;
                }
            } else {
                image = textures.get(in.texture);
            }
        }
        if (image == nullptr) {
            out.source = Source::Missing;
            if (textures.firstFailure(in.texture))
                diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                 "'" + name + "' could not be read; the faces it paints print mid grey");
            return out;
        }
        out.image = image;
        out.source = Source::Image;
        if (wem::IsEnvironmentMapping(in.mapping)) {
            // A reflection has no colour without a camera: it gives its mean.
            out.source = Source::Mean;
            if (in.mapping == wem::UVMappingMode::EnvCube) {
                out.mean = MeanOf(*image);
            } else {
                const std::array<f32, 3> disk = CentreDiskMean(*image, 1.0f);
                out.mean = {disk[0], disk[1], disk[2], 1.0f};
            }
        }
        return out;
    }
};

} // namespace

const tx::Texture* PrintTextures::get(u32 texture) {
    auto found = byIndex_.find(texture);
    if (found == byIndex_.end()) {
        std::optional<tx::Texture> decoded;
        if (const auto baked = staged_.baked.baked.find(texture); baked != staged_.baked.baked.end()) {
            decoded = baked->second.texture;
            decoded->format(tx::PixelFormat::RGBA8);
        } else if (provider_ != nullptr && staged_.document && texture < staged_.document->textures.size()) {
            decoded = DecodeRgba8(*provider_, staged_.document->textures[texture]);
        }
        if (decoded && (decoded->width() == 0 || decoded->height() == 0))
            decoded.reset();
        found = byIndex_.emplace(texture, std::move(decoded)).first;
    }
    return found->second ? &*found->second : nullptr;
}

const tx::Texture* PrintTextures::byPath(const std::string& path) {
    auto found = byPath_.find(path);
    if (found == byPath_.end()) {
        std::optional<tx::Texture> decoded;
        if (provider_ != nullptr) {
            wem::TextureRef ref;
            ref.path = path;
            decoded = DecodeRgba8(*provider_, ref);
        }
        if (decoded && (decoded->width() == 0 || decoded->height() == 0))
            decoded.reset();
        found = byPath_.emplace(path, std::move(decoded)).first;
    }
    return found->second ? &*found->second : nullptr;
}

MaterialColour::MaterialColour(const Vector4f& srgb) : factor_(srgb) {}

MaterialColour::MaterialColour(const wem::Document& document, const PrintColourAt& at, PrintTextures& textures,
                         wem::Diagnostics& diagnostics)
    : glow_(at.glowAsColour) {
    // Diablo III's shaders never multiply the vertex colour into the albedo:
    // the static families bake their light there (d3_standard.slang).
    tintIsLight_ = at.tintIsLight || at.profile == wem::ProfileId::Diablo3;
    linear_ = BlendsLinear(at.profile);
    team_ = linear_ ? Vector3f{ToLinear(at.teamColour.x), ToLinear(at.teamColour.y), ToLinear(at.teamColour.z)}
                    : at.teamColour;
    const wem::Material* material = nullptr;
    const wem::ProfileMaterialSet* set = nullptr;
    if (at.model < document.models.size()) {
        const wem::Model& model = document.models[at.model];
        set = model.setFor(at.profile);
        material = wem::Resolve(model, at.slot, at.profile, set != nullptr ? set->defaultLook : 0);
    }
    if (material == nullptr) {
        // Bound to nothing: drawn untextured, printed mid grey.
        linear_ = false;
        factor_ = {0.5f, 0.5f, 0.5f, 1.0f};
        return;
    }
    const wem::CommonMaterial& common = material->Common();
    if (common.alphaTestThreshold > 0.0f)
        keyThreshold_ = common.alphaTestThreshold;
    const InputMaker make{document, at, textures, diagnostics};
    u32 layerCount = 1;
    if (const wem::CompositeBody* body = common.composite())
        layerCount = static_cast<u32>(body->layers.size());
    else if (const wem::CombinersBody* body = common.combiners())
        layerCount = static_cast<u32>(body->stages.size());
    else if (common.legacy() != nullptr)
        layerCount = static_cast<u32>(wem::LegacySlot::Count);
    const ChannelsAt channels(document, at.model, at.pose);
    LayerAt whole;
    whole.seconds = channels.seconds();
    const std::vector<LayerAt> layers =
        set != nullptr ? LayersAt(document.models[at.model], *material, set->profile, at.slot, set->defaultLook,
                                  layerCount, channels, whole)
                       : std::vector<LayerAt>(layerCount);
    // One input as layer @p i draws it now: its weight its alpha, tinted by its colour.
    const auto layerInput = [&](u32 i, const wem::TextureInput& in, bool data, bool alphaIsFade = true) {
        const LayerAt& layer = i < layers.size() ? layers[i] : whole;
        Input out = make(layer.moved(in), data);
        if (alphaIsFade)
            out.weight *= layer.alpha;
        out.constant = {out.constant.x * layer.colour.x, out.constant.y * layer.colour.y,
                        out.constant.z * layer.colour.z, out.constant.w};
        return out;
    };
    // StarCraft II's colour layer keeps its team mask in its alpha, not a fade.
    const bool starcraft = wem::GameOf(at.profile) == wem::Game::StarCraft;

    if (const wem::CompositeBody* body = common.composite()) {
        for (u32 i = 0; i < body->layers.size(); ++i) {
            const wem::CompositeLayer& layer = body->layers[i];
            switch (layer.target) {
            case wem::SurfaceChannel::Color:
                if (const std::optional<Fold> fold = CompositeFold(layer.op))
                    steps_.push_back({layerInput(i, layer.input, false, !starcraft), *fold, Fold::Set});
                break;
            case wem::SurfaceChannel::Emissive:
                if (glow_) {
                    Input glow = layerInput(i, layer.input, false);
                    glow.weight *= layers[i].emissive;
                    emissive_.push_back(glow);
                }
                break;
            case wem::SurfaceChannel::Coverage:
                coverage_.push_back(layerInput(i, layer.input, true));
                break;
            default:
                break;
            }
        }
        factor_ = body->diffuseFactor;
        // A composite's emissive factor is a gain on its emissive layers.
        emissiveFactor_ = Rgb(body->emissiveFactor);
        if (Peak(emissiveFactor_) <= 0.0f)
            emissiveFactor_ = {1.0f, 1.0f, 1.0f};
    } else if (const wem::CombinersBody* body = common.combiners()) {
        for (u32 i = 0; i < body->stages.size(); ++i) {
            const wem::CombinerStage& stage = body->stages[i];
            // Stage 0 seeds the register whatever its op; an added stage after it is light.
            const std::optional<Fold> fold = i == 0 ? std::optional<Fold>(Fold::Set) : CombinerFold(stage.rgb);
            if (fold)
                steps_.push_back({layerInput(i, stage.input, false), *fold, CombinerAlphaFold(stage.alpha)});
        }
        factor_ = body->diffuseFactor;
    } else if (const wem::LegacyDeferredBody* body = common.legacy()) {
        const auto slot = [](wem::LegacySlot s) { return static_cast<u32>(s); };
        if (const wem::TextureInput* diffuse = body->find(wem::LegacySlot::Diffuse))
            steps_.push_back({layerInput(slot(wem::LegacySlot::Diffuse), *diffuse, false), Fold::Set, Fold::Set});
        if (const wem::TextureInput* detail = body->find(wem::LegacySlot::Detail))
            steps_.push_back({layerInput(slot(wem::LegacySlot::Detail), *detail, false), Fold::Blend, Fold::Keep});
        if (const wem::TextureInput* emissive = body->find(wem::LegacySlot::Emissive); emissive && glow_)
            emissive_.push_back(layerInput(slot(wem::LegacySlot::Emissive), *emissive, false));
        factor_ = body->diffuseFactor;
        emissiveFactor_ = Rgb(body->emissiveFactor);
    } else if (const wem::PbrDeferredBody* body = common.pbr()) {
        // A Warcraft III HD layer: one layer, its flipbooks a slot each.
        pbr_ = true;
        const LayerAt& layer = layers.empty() ? whole : layers.front();
        const auto slotInput = [&](const wem::TextureInput& in, u32 textureSlot, bool data) {
            return make(layer.moved(whole.moved(in), textureSlot), data);
        };
        if (const wem::TextureInput* base = body->find(wem::PbrSlot::BaseColor))
            base_ = slotInput(*base, 0, false);
        if (const wem::TextureInput* orm = body->find(wem::PbrSlot::Orm))
            orm_ = slotInput(*orm, 2, true);
        if (const wem::TextureInput* team = body->find(wem::PbrSlot::TeamColorMask))
            teamInput_ = slotInput(*team, 4, false);
        if (const wem::TextureInput* emissive = body->find(wem::PbrSlot::Emissive); emissive && glow_)
            emissive_.push_back(slotInput(*emissive, 3, false));
        factor_ = body->baseColorFactor;
        factor_.w *= layer.alpha;
        emissiveFactor_ = body->emissiveFactor * layer.emissive;
    }
    // A whole-material colour and alpha (a WoW M2Color) multiply it all.
    factor_ = {factor_.x * whole.colour.x, factor_.y * whole.colour.y, factor_.z * whole.colour.z,
               factor_.w * whole.alpha};
}

Vector4f MaterialColour::sample(const Input& in, std::span<const Vector2f> uv) const {
    Vector4f s{1.0f, 1.0f, 1.0f, 1.0f};
    bool stored = false; // read from a file: encoded unless data
    switch (in.source) {
    case Source::Constant:
        break;
    case Source::Image: {
        Vector2f p = uv.empty() ? Vector2f{0.0f, 0.0f} : uv[std::min<std::size_t>(in.uvSet, uv.size() - 1)];
        if (in.transformed)
            p = {in.transform[0][0] * p.x + in.transform[0][1] * p.y + in.transform[0][2],
                 in.transform[1][0] * p.x + in.transform[1][1] * p.y + in.transform[1][2]};
        const std::array<f32, 4> v = SampleBilinear(*in.image, p, in.wrapU, in.wrapV);
        s = {v[0], v[1], v[2], v[3]};
        stored = true;
        break;
    }
    case Source::Mean:
        s = in.mean;
        stored = true;
        break;
    case Source::Team:
        s = {team_.x, team_.y, team_.z, 1.0f};
        break;
    case Source::Light:
        s = {0.0f, 0.0f, 0.0f, 0.0f};
        break;
    case Source::Missing:
        s = {0.5f, 0.5f, 0.5f, 1.0f};
        stored = true;
        break;
    }
    if (stored && linear_ && !in.data)
        s = {ToLinear(s.x), ToLinear(s.y), ToLinear(s.z), s.w};
    return {s.x * in.constant.x, s.y * in.constant.y, s.z * in.constant.z, s.w * in.constant.w};
}

Vector4f MaterialColour::folded(std::span<const Vector2f> uv) const {
    Vector3f rgb{1.0f, 1.0f, 1.0f};
    f32 alpha = 1.0f;
    f32 seedAlpha = 1.0f;
    bool seeded = false;
    for (const Step& step : steps_) {
        if (step.input.source == Source::Light)
            continue;
        const Vector4f s = sample(step.input, uv);
        const Vector3f c = Rgb(s);
        const f32 w = step.input.weight;
        if (!seeded) {
            rgb = c;
            alpha = s.w * w;
            seedAlpha = s.w;
            seeded = true;
            continue;
        }
        switch (step.rgb) {
        case Fold::Set:
            rgb = c;
            break;
        case Fold::Key:
            if (s.w * w >= keyThreshold_)
                rgb = c;
            break;
        case Fold::Blend:
        case Fold::Decal:
            rgb = Lerp(rgb, c, std::clamp(s.w * w, 0.0f, 1.0f));
            break;
        case Fold::Mod:
            rgb = Lerp(rgb, Times(rgb, c), w);
            break;
        case Fold::Mod2x:
            rgb = Lerp(rgb, Times(rgb, c * 2.0f), w);
            break;
        case Fold::Fade:
            rgb = Lerp(rgb, c, std::clamp(w, 0.0f, 1.0f));
            break;
        case Fold::MaskedMod:
            rgb = Times(rgb, Lerp(c, Vector3f{1.0f, 1.0f, 1.0f}, seedAlpha));
            break;
        case Fold::MaskedMod2x:
            rgb = Times(rgb, Lerp(c * 2.0f, Vector3f{1.0f, 1.0f, 1.0f}, seedAlpha));
            break;
        case Fold::Keep:
            break;
        }
        switch (step.alpha) {
        case Fold::Set:
            if (step.rgb == Fold::Set)
                alpha = s.w * w;
            break;
        case Fold::Mod:
            alpha *= 1.0f + (s.w - 1.0f) * w;
            break;
        case Fold::Mod2x:
            alpha = std::min(1.0f, alpha * 2.0f * s.w);
            break;
        default:
            break;
        }
    }
    for (const Input& mask : coverage_)
        alpha *= sample(mask, uv).w * mask.weight;
    rgb = Times(rgb, Rgb(factor_));
    alpha *= factor_.w;
    Vector3f glow{0.0f, 0.0f, 0.0f};
    for (const Input& emissive : emissive_)
        glow = glow + Rgb(sample(emissive, uv)) * emissive.weight;
    rgb = rgb + Times(glow, emissiveFactor_);
    return {rgb.x, rgb.y, rgb.z, alpha};
}

Vector4f MaterialColour::reforged(std::span<const Vector2f> uv) const {
    const Vector4f base = base_ ? sample(*base_, uv) : Vector4f{1.0f, 1.0f, 1.0f, 1.0f};
    Vector3f rgb = Times(Rgb(base), Rgb(factor_));
    Vector3f glow{0.0f, 0.0f, 0.0f};
    for (const Input& emissive : emissive_)
        glow = glow + Rgb(sample(emissive, uv)) * emissive.weight;
    glow = Times(glow, emissiveFactor_);
    if (teamInput_ && orm_) {
        // Reforged's multi-layer blend (hd_ps_material.slang, sampleHDMaterialFrom):
        // the hue moves to the team's by sqrt(w), the brightness stays the art's
        // unless the team colour is darker.
        const f32 w = std::clamp(sample(*orm_, uv).w, 0.0f, 1.0f);
        const Vector3f team = Rgb(sample(*teamInput_, uv));
        const f32 maxTeam = Peak(team);
        const f32 maxBase = Peak(rgb);
        const Vector3f baseN = rgb * (1.0f / (kHueGuard + maxBase));
        rgb = Lerp(baseN, team * (1.0f / (kHueGuard + maxTeam)), std::sqrt(w));
        rgb = rgb * (maxBase + kTeamLuminancePull * w * w * (std::min(maxTeam, maxBase) - maxBase));
        glow = Lerp(glow, Times(glow, team), w);
    }
    rgb = rgb + glow;
    return {rgb.x, rgb.y, rgb.z, base.w * factor_.w};
}

std::vector<PrintTextures> TexturesOf(const PrintDraft& draft) {
    std::vector<PrintTextures> textures;
    textures.reserve(1 + draft.childStaged.size());
    textures.emplace_back(draft.staged, draft.request.subject.provider);
    for (const PrintChildStaged& staged : draft.childStaged)
        textures.emplace_back(staged.staged, staged.provider);
    return textures;
}

MaterialColour PartColour(PrintDraft& draft, u32 index, std::vector<PrintTextures>& textures,
                          std::optional<u32> teamOverride) {
    const PrintPart& part = draft.parts[index];
    const PrintChildDraft* child = part.actor > 0 ? &draft.children[part.actor - 1] : nullptr;
    const PrintChildStaged* staged = child ? &draft.childStaged[child->staged] : nullptr;
    PrintColourAt at;
    at.profile = staged ? staged->staged.profile : draft.staged.profile;
    const u32 team = teamOverride ? *teamOverride : staged ? staged->teamColor : draft.request.teamColor;
    at.teamColour = {static_cast<f32>(team & 0xFFu) / 255.0f, static_cast<f32>((team >> 8) & 0xFFu) / 255.0f,
                     static_cast<f32>((team >> 16) & 0xFFu) / 255.0f};
    at.glowAsColour = draft.request.options.glowAsColour;
    at.pose = child ? child->pose : draft.pose;
    // A map object's vertex colour is its interior's baked light (§7).
    at.tintIsLight = !child && draft.report.formatId == "wmo" && !draft.request.options.printLitBuildings;
    at.model = part.model;
    at.slot = part.materialSlot;
    const wem::Document& document = staged ? *staged->staged.document : *draft.staged.document;
    return MaterialColour(document, at, textures[child ? 1 + child->staged : 0], draft.report.diagnostics);
}

Vector4f MaterialColour::at(std::span<const Vector2f> uv, const Vector4f& tint) const {
    Vector4f c = pbr_ ? reforged(uv) : folded(uv);
    Vector3f t = tintIsLight_ ? Vector3f{1.0f, 1.0f, 1.0f} : Rgb(tint);
    if (linear_)
        t = {ToLinear(t.x), ToLinear(t.y), ToLinear(t.z)};
    Vector3f rgb = Times(Rgb(c), t);
    if (linear_)
        rgb = {ToSrgb(rgb.x), ToSrgb(rgb.y), ToSrgb(rgb.z)};
    return {std::clamp(rgb.x, 0.0f, 1.0f), std::clamp(rgb.y, 0.0f, 1.0f), std::clamp(rgb.z, 0.0f, 1.0f),
            std::clamp(c.w * tint.w, 0.0f, 1.0f)};
}

} // namespace whiteout::flakes::print

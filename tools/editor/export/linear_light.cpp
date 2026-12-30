#include "linear_light.h"

#include "color_math.h"
#include "multitex_layers.h"
#include "premultiplied_bake.h"
#include "refraction_particle_bake.h"
#include "texture_bakes.h"

#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/model.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;
using wem::geom::AttrType;

using Value = std::array<f32, 3>;

/// The alpha a surface drawn by its rim alone keeps. The game skips a layer
/// whose alpha is 0 as a byte, and its alpha test drops the texels this leaves.
constexpr f32 kLeastAlpha = 0.01f;

f32 AddedLight(f32 shown) {
    return std::pow(std::max(shown, 0.0f), color::kAddedLightPower);
}

/// What an alpha over a picture as bright as @p glow (`BakedTexture::glow`) is
/// raised to: 1 leaves a cover as authored, an added light takes the full power.
f32 FadePower(f32 glow) {
    return 1.0f + (color::kAddedLightPower - 1.0f) * glow;
}

/// @p tint over such a picture: a cover's shows as it is.
f32 TintOver(f32 tint, f32 glow) {
    const f32 light = AddedLight(tint);
    return color::LinearToSrgb(light +
                               (color::SrgbToLinear(std::max(tint, 0.0f)) - light) * (1.0f - glow));
}

f32 GlowOf(const std::map<u32, BakedTexture>& baked, u32 texture) {
    const auto bake = baked.find(texture);
    return bake != baked.end() ? bake->second.glow : 0.0f;
}

// ---- pictures ---------------------------------------------------------------

/// @p image (RGBA8), added to the scene, as linear light with its mips: the
/// alpha how bright a texel shows, the colour what makes that the light it
/// adds. Not @p weighed, the alpha counts for nothing and stays.
tx::Texture LightOf(const tx::Texture& image, bool weighed) {
    std::array<f32, 256> light{};
    for (usize i = 0; i < light.size(); ++i)
        light[i] = AddedLight(static_cast<f32>(i) / 255.0f);
    const std::span<const u8> px = image.mipData(0);
    std::vector<std::array<f32, 4>> level;
    u32 w = image.width();
    u32 h = image.height();
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h);
    for (u32 l = 0; l < out.mipCount(); ++l) {
        const auto at = [&](usize p) -> std::array<f32, 4> {
            if (l > 0)
                return level[p];
            const f32 by = weighed ? light[px[p * 4 + 3]] : 1.0f;
            return {light[px[p * 4]] * by, light[px[p * 4 + 1]] * by, light[px[p * 4 + 2]] * by,
                    px[p * 4 + 3] / 255.0f};
        };
        const usize texels = static_cast<usize>(w) * h;
        // A texel that adds nothing takes the picture's hue, which a filter blends in.
        std::array<f64, 3> sum{};
        for (usize p = 0; p < texels; ++p)
            for (usize c = 0; c < 3; ++c)
                sum[c] += at(p)[c];
        const f64 most = std::max({sum[0], sum[1], sum[2], 1e-9});
        const std::span<u8> dst = out.mipData(l);
        for (usize p = 0; p < texels; ++p) {
            const std::array<f32, 4> v = at(p);
            const f32 shown =
                std::pow(std::max({v[0], v[1], v[2]}), 1.0f / color::kAddedLightPower);
            const u8 alpha = color::UnitToByte(weighed ? shown : v[3]);
            const f32 over = weighed ? alpha / 255.0f : 1.0f;
            for (usize c = 0; c < 3; ++c)
                dst[p * 4 + c] = color::UnitToByte(color::LinearToSrgb(
                    over > 0.0f ? v[c] / over : static_cast<f32>(sum[c] / most)));
            dst[p * 4 + 3] = alpha;
        }
        const u32 nw = std::max(w / 2, 1u);
        const u32 nh = std::max(h / 2, 1u);
        std::vector<std::array<f32, 4>> next(static_cast<usize>(nw) * nh);
        for (u32 y = 0; y < nh; ++y)
            for (u32 x = 0; x < nw; ++x)
                for (const auto& [dx, dy] : {std::pair{0u, 0u}, {1u, 0u}, {0u, 1u}, {1u, 1u}}) {
                    const std::array<f32, 4> from =
                        at(static_cast<usize>(std::min(y * 2 + dy, h - 1)) * w +
                           std::min(x * 2 + dx, w - 1));
                    for (usize c = 0; c < 4; ++c)
                        next[static_cast<usize>(y) * nw + x][c] += from[c] * 0.25f;
                }
        level = std::move(next);
        w = nw;
        h = nh;
    }
    return out;
}

/// What an added texel's alpha does: it weighs the colour, does that and is
/// tested as well (which keeps it apart from the colour), counts for nothing,
/// or hides the scene under a colour added whole (blend 7).
enum class Added : u8 { Weighed, Tested, Whole, Covers };

/// @p image (RGBA8), a particle's or a ribbon's, as linear light, @p gain times
/// as much where it weighs. Its levels are the client's, each filtered before
/// anything is made of it: @p chain says they are there.
tx::Texture LightOfLevels(const tx::Texture& image, bool chain, Added added, f32 gain) {
    u32 w = image.width();
    u32 h = image.height();
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h);
    std::vector<TexelLight> level;
    const auto read = [&](std::span<const u8> px) {
        level.resize(px.size() / 4);
        for (usize p = 0; p < level.size(); ++p)
            for (usize c = 0; c < 4; ++c)
                level[p][c] = px[p * 4 + c] / 255.0f;
    };
    read(image.mipData(0));
    for (u32 l = 0; l < out.mipCount(); ++l) {
        if (l > 0) {
            const u32 nw = std::max(w / 2, 1u);
            const u32 nh = std::max(h / 2, 1u);
            if (chain && l < image.mipCount()) {
                read(image.mipData(l));
            } else {
                std::vector<TexelLight> next(static_cast<usize>(nw) * nh);
                for (u32 y = 0; y < nh; ++y)
                    for (u32 x = 0; x < nw; ++x)
                        for (const auto& [dx, dy] :
                             {std::pair{0u, 0u}, {1u, 0u}, {0u, 1u}, {1u, 1u}})
                            for (usize c = 0; c < 4; ++c)
                                next[static_cast<usize>(y) * nw + x][c] +=
                                    0.25f *
                                    level[static_cast<usize>(std::min(y * 2 + dy, h - 1)) * w +
                                          std::min(x * 2 + dx, w - 1)][c];
                level = std::move(next);
            }
            w = nw;
            h = nh;
        }
        // A texel that adds nothing takes the level's hue, which a filter blends in.
        Value sum{};
        for (const TexelLight& t : level)
            for (usize c = 0; c < 3; ++c)
                sum[c] += AddedLight(t[c] * t[3]);
        const f32 most = std::max({sum[0], sum[1], sum[2], 1e-9f});
        const std::span<u8> dst = out.mipData(l);
        for (usize p = 0; p < level.size() && p * 4 + 3 < dst.size(); ++p) {
            const TexelLight& t = level[p];
            TexelLight light{};
            if (added == Added::Weighed) {
                const f32 shown = Brightest(t) * t[3];
                const u8 alpha =
                    color::UnitToByte(std::max(shown, std::min(gain * AddedLight(shown), 1.0f)));
                for (usize c = 0; c < 3; ++c)
                    light[c] = alpha > 0 ? gain * AddedLight(t[c] * t[3]) / (alpha / 255.0f)
                                         : sum[c] / most;
                light[3] = alpha / 255.0f;
            } else {
                const f32 power =
                    added == Added::Covers ? OverLinearPower(t[3]) : color::kAddedLightPower;
                for (usize c = 0; c < 3; ++c)
                    light[c] = std::pow(t[c], power);
                light[3] = added == Added::Tested ? AddedLight(t[3]) : t[3];
            }
            for (usize c = 0; c < 3; ++c)
                dst[p * 4 + c] = color::UnitToByte(color::LinearToSrgb(light[c]));
            dst[p * 4 + 3] = color::UnitToByte(light[3]);
        }
    }
    return out;
}

/// Of the light of @p image (RGBA8), the share that hides what it is over.
f32 HidingShare(const tx::Texture& image) {
    const std::span<const u8> px = image.mipData(0);
    f64 light = 0.0;
    f64 hides = 0.0;
    for (usize p = 0; p + 3 < px.size(); p += 4) {
        const f64 bright = std::max({px[p], px[p + 1], px[p + 2]});
        light += bright;
        hides += bright * px[p + 3] / 255.0;
    }
    return light > 0.0 ? static_cast<f32>(hides / light) : 1.0f;
}

/// The mean linear colour of @p image (RGBA8), a texel counted by its alpha.
Vector3f MeanColour(const tx::Texture& image) {
    std::array<f64, 256> linear{};
    for (usize i = 0; i < linear.size(); ++i)
        linear[i] = color::SrgbToLinear(static_cast<f32>(i) / 255.0f);
    const std::span<const u8> px = image.mipData(0);
    std::array<f64, 4> sum{};
    for (usize p = 0; p + 3 < px.size(); p += 4) {
        for (usize c = 0; c < 3; ++c)
            sum[c] += linear[px[p + c]] * px[p + 3];
        sum[3] += px[p + 3];
    }
    if (sum[3] <= 0.0)
        return {1.0f, 1.0f, 1.0f};
    return {static_cast<f32>(sum[0] / sum[3]), static_cast<f32>(sum[1] / sum[3]),
            static_cast<f32>(sum[2] / sum[3])};
}

/// The colour next to nothing @p image shows is darker than, channel by channel.
Vector3f LeastColour(const tx::Texture& image) {
    std::array<std::array<f64, 256>, 3> seen{};
    f64 all = 0.0;
    const std::span<const u8> px = image.mipData(0);
    for (usize i = 0; i + 3 < px.size(); i += 4) {
        for (u32 c = 0; c < 3; ++c)
            seen[c][px[i + c]] += px[i + 3];
        all += px[i + 3];
    }
    std::array<f32, 3> out{};
    for (u32 c = 0; c < 3 && all > 0.0; ++c) {
        u32 level = 0;
        for (f64 under = seen[c][0]; under < all * 0.02 && level < 255;)
            under += seen[c][++level];
        out[c] = color::SrgbToLinear(static_cast<f32>(level) / 255.0f);
    }
    return {out[0], out[1], out[2]};
}

/// The chain's first stage, when its texture is all the chain draws.
const wem::CombinerStage* SoleTexture(const wem::CommonMaterial& common) {
    const wem::CombinersBody* body = common.combiners();
    if (body == nullptr || body->stages.empty() || !body->stages.front().input.hasTexture())
        return nullptr;
    for (usize i = 1; i < body->stages.size(); ++i)
        if (body->stages[i].rgb != wem::CombinerOp::Pass ||
            body->stages[i].alpha != wem::CombinerOp::Pass)
            return nullptr;
    return &body->stages.front();
}

/// Whether nothing reads texture @p index but materials of set @p profile that
/// add it by its alpha.
bool OnlyAdded(const wem::Document& document, wem::ProfileId profile, u32 index) {
    for (const wem::Model& model : document.models)
        for (const wem::ProfileMaterialSet& set : model.profileSets)
            for (const wem::Material& material : set.materials) {
                const wem::CommonMaterial& common = material.Common();
                if (set.profile == profile && common.blend == wem::BlendMode::AdditiveAlpha &&
                    SoleTexture(common) != nullptr)
                    continue;
                for (u32 ordinal = 0; ordinal < common.ordinalCount(); ++ordinal)
                    if (const wem::TextureInput* input = common.inputAt(ordinal);
                        input && input->texture == index)
                        return false;
            }
    const std::vector<wem::TextureUser> users = wem::FindTextureUsers(document, index);
    return std::none_of(users.begin(), users.end(), [](const wem::TextureUser& user) {
        return user.kind == wem::TextureUser::Kind::Node;
    });
}

/// Whether stage @p at of @p common adds its texture over a surface the stages
/// before it drew.
bool AddsOver(const wem::CommonMaterial& common, usize at) {
    const wem::CombinerStage& stage = common.combiners()->stages[at];
    return at > 0 && stage.input.hasTexture() &&
           (stage.rgb == wem::CombinerOp::Add || stage.rgb == wem::CombinerOp::AddAlpha) &&
           (common.blend == wem::BlendMode::Opaque || common.blend == wem::BlendMode::AlphaKey ||
            common.blend == wem::BlendMode::AlphaBlend);
}

// ---- edge fades -------------------------------------------------------------

/// What @p fade leaves of a surface whose normal is @p facing (|n.v|).
f32 EdgeFadeAt(const Vector3f& fade, f32 facing) {
    const f32 span = fade.x - fade.y;
    const f32 t = span == 0.0f ? (facing >= fade.x ? 1.0f : 0.0f) : (facing - fade.y) / span;
    return std::pow(std::clamp(t, 0.0f, 1.0f), fade.z);
}

/// What it leaves on average of a round body, by the area each angle covers on
/// screen, @p power being what an alpha of the surface is raised to.
f32 MeanEdgeFade(const Vector3f& fade, f32 power) {
    constexpr u32 kAngles = 200;
    f32 sum = 0.0f;
    for (u32 i = 0; i < kAngles; ++i) {
        const f32 facing = (static_cast<f32>(i) + 0.5f) / kAngles;
        sum += std::pow(EdgeFadeAt(fade, facing), power) * 2.0f * facing / kAngles;
    }
    return sum;
}

// ---- tracks -----------------------------------------------------------------

/// The ids of the @p kind channels of @p at that reach the whole draw: the
/// material's own and its first layer's.
std::vector<u32> ChannelsOf(const wem::Model& model, const wem::MaterialChannelRef& at,
                            wem::Channel kind) {
    const AttrType type = kind == wem::Channel::Color          ? AttrType::F32x3
                          : kind == wem::Channel::TextureIndex ? AttrType::U32
                                                               : AttrType::F32;
    std::vector<u32> ids;
    for (const wem::AnimChannel& channel : model.animChannels.channels) {
        const wem::TrackTarget& target = channel.target;
        if (target.kind == wem::TrackTarget::Kind::MaterialLayer && target.channel == kind &&
            target.material.profile == at.profile && target.material.slot == at.slot &&
            target.material.look == at.look &&
            (target.sub == 0 || target.sub == wem::kWholeMaterial) && channel.valueType == type)
            ids.push_back(channel.id);
    }
    return ids;
}

bool OnLayer(const wem::Model& model, u32 id) {
    return model.animChannels.find(id)->target.sub == 0;
}

/// Calls @p fn(clip, track) for each keyed track of channel @p id.
template <class Document, class Fn>
void EachTrack(Document& document, u32 model, u32 id, Fn&& fn) {
    const AttrType type = document.models[model].animChannels.find(id)->valueType;
    for (auto& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (auto& container : clip.containers)
            for (auto& track : container.subTracks)
                if (track.channel == id && track.keyCount() > 0 && track.wellSized(type))
                    fn(clip, track);
    }
}

/// Every key of channel @p id, @p T lanes of them, through @p fn. A curve's
/// tangents do not survive that, and it goes on as straight lines.
template <class T, class Fn>
void RewriteKeys(wem::Document& document, u32 model, u32 id, Fn&& fn) {
    EachTrack(document, model, id, [&](wem::Clip&, wem::SubTrack& track) {
        const usize stride = wem::ValuesPerKey(track.interp) * sizeof(T);
        std::vector<u8> keys(track.keyCount() * sizeof(T));
        for (usize k = 0; k < track.keyCount(); ++k) {
            T value{};
            std::memcpy(&value, track.values.data() + k * stride, sizeof(T));
            fn(value);
            std::memcpy(keys.data() + k * sizeof(T), &value, sizeof(T));
        }
        if (stride > sizeof(T)) {
            track.interp = wem::Interpolation::Linear;
            track.tcb.clear();
        }
        track.values = std::move(keys);
    });
    wem::AnimChannel& channel = *document.models[model].animChannels.find(id);
    if (channel.hasInitValue()) {
        T value{};
        std::memcpy(&value, channel.initValue.data(), sizeof(T));
        fn(value);
        std::memcpy(channel.initValue.data(), &value, sizeof(T));
    }
}

void RemoveChannels(wem::Document& document, u32 model, const std::vector<u32>& ids) {
    const auto gone = [&](u32 id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
    std::erase_if(document.models[model].animChannels.channels,
                  [&](const wem::AnimChannel& channel) { return gone(channel.id); });
    for (wem::Clip& clip : document.clips)
        if (clip.model == model)
            for (wem::SubTrackContainer& container : clip.containers)
                std::erase_if(container.subTracks,
                              [&](const wem::SubTrack& track) { return gone(track.channel); });
}

/// A product of tracks: one value, or its keys on every clip of one clock.
struct Curve {
    struct Keys {
        u32 clip = 0;
        wem::Interpolation interp = wem::Interpolation::Linear;
        std::vector<f32> times;
        std::vector<Value> values;
    };
    Value still{1, 1, 1};
    std::vector<Keys> clips; ///< None: it is @ref still throughout.
};

/// The keys of channel @p id: their mean, whether every animation shows it all
/// along (one without a key shows 1), and the global loop they are on.
struct Shown {
    Value mean{1, 1, 1};
    bool still = true;
    u32 loop = wem::kInvalidIndex;
};
Shown ShownBy(const wem::Document& document, u32 model, u32 id) {
    Shown out;
    const usize lanes =
        document.models[model].animChannels.find(id)->valueType == AttrType::F32x3 ? 3 : 1;
    std::set<const wem::Clip*> keyed;
    std::array<f64, 3> sum{};
    Value low, high;
    low.fill(std::numeric_limits<f32>::max());
    high.fill(std::numeric_limits<f32>::lowest());
    usize count = 0;
    EachTrack(document, model, id, [&](const wem::Clip& clip, const wem::SubTrack& track) {
        keyed.insert(&clip);
        if (wem::IsGlobalLoop(clip) && out.loop == wem::kInvalidIndex)
            out.loop = static_cast<u32>(&clip - document.clips.data());
        const usize stride = wem::ValuesPerKey(track.interp) * lanes;
        for (usize k = 0; k < track.keyCount(); ++k, ++count)
            for (usize c = 0; c < 3; ++c) {
                f32 v = 0.0f;
                std::memcpy(&v, track.values.data() + (k * stride + c % lanes) * sizeof(f32),
                            sizeof(f32));
                sum[c] += v;
                low[c] = std::min(low[c], v);
                high[c] = std::max(high[c], v);
            }
    });
    if (count == 0)
        return out;
    const bool everywhere =
        out.loop != wem::kInvalidIndex ||
        std::all_of(document.clips.begin(), document.clips.end(), [&](const auto& clip) {
            return clip.model != model || wem::IsGlobalLoop(clip) || keyed.contains(&clip);
        });
    for (usize c = 0; c < 3; ++c) {
        out.mean[c] = static_cast<f32>(sum[c] / static_cast<f64>(count));
        out.still = out.still && high[c] - low[c] < 1e-4f &&
                    (everywhere || std::abs(high[c] - 1.0f) < 1e-4f);
    }
    return out;
}

/// What channels @p ids multiply to, each value through @p read first. Two on
/// clocks of their own have no product a track can hold: the first one's is
/// kept, and the others count by their mean.
template <class Read>
Curve ProductOf(const wem::Document& document, u32 model, const std::vector<u32>& ids,
                Read&& read) {
    Curve out;
    std::vector<u32> moving;
    u32 loop = wem::kInvalidIndex;
    for (const u32 id : ids) {
        const Shown shown = ShownBy(document, model, id);
        if (shown.still || (!moving.empty() && shown.loop != loop)) {
            for (usize c = 0; c < 3; ++c)
                out.still[c] *= read(shown.mean[c]);
            continue;
        }
        loop = shown.loop;
        moving.push_back(id);
    }
    for (u32 c = 0; !moving.empty() && c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model ||
            (loop != wem::kInvalidIndex ? c != loop : wem::IsGlobalLoop(clip)))
            continue;
        std::vector<const wem::SubTrack*> tracks;
        bool steps = true;
        for (const u32 id : moving) {
            const wem::SubTrack* track = wem::FindSubTrack(clip, id);
            const AttrType type = document.models[model].animChannels.find(id)->valueType;
            tracks.push_back(track && track->keyCount() > 0 && track->wellSized(type) ? track
                                                                                      : nullptr);
            steps = steps &&
                    (tracks.back() == nullptr || tracks.back()->interp == wem::Interpolation::Step);
        }
        std::set<i32> times;
        for (const wem::SubTrack* track : tracks)
            for (usize k = 0; track != nullptr && k < track->keyCount(); ++k) {
                const i32 ms = static_cast<i32>(wem::Milliseconds(track->times[k]));
                times.insert(ms);
                // A step between straight lines takes a millisecond.
                if (!steps && track->interp == wem::Interpolation::Step && ms > 0)
                    times.insert(ms - 1);
            }
        if (times.empty())
            times.insert(0);
        const std::vector<i32> at(times.begin(), times.end());
        Curve::Keys keys;
        keys.clip = c;
        keys.interp = steps ? wem::Interpolation::Step : wem::Interpolation::Linear;
        keys.values.assign(at.size(), out.still);
        for (const i32 ms : at)
            keys.times.push_back(static_cast<f32>(ms) / 1000.0f);
        for (usize t = 0; t < tracks.size(); ++t) {
            if (tracks[t] == nullptr)
                continue;
            const AttrType type = document.models[model].animChannels.find(moving[t])->valueType;
            const usize lanes = type == AttrType::F32x3 ? 3 : 1;
            const Value one{1, 1, 1};
            const std::vector<u8> bytes = wem::SampleSubTrackBatch(
                clip, *tracks[t], type, at,
                std::span<const u8>(reinterpret_cast<const u8*>(one.data()), lanes * sizeof(f32)),
                false, true);
            for (usize k = 0; k < at.size(); ++k)
                for (usize l = 0; l < 3; ++l) {
                    f32 v = 1.0f;
                    std::memcpy(&v, bytes.data() + (k * lanes + l % lanes) * sizeof(f32),
                                sizeof(f32));
                    keys.values[k][l] *= read(v);
                }
        }
        out.clips.push_back(std::move(keys));
    }
    return out;
}

/// Key @p curve, times @p by, on a new channel that drives @p target.
template <class T>
void WriteCurve(wem::Document& document, u32 model, const wem::TrackTarget& target,
                const Curve& curve, const T& by) {
    constexpr usize lanes = sizeof(T) / sizeof(f32);
    Value scale{};
    std::memcpy(scale.data(), &by, sizeof(T));
    wem::AnimChannelTable& table = document.models[model].animChannels;
    wem::AnimChannel channel;
    channel.id = table.nextFreeId();
    channel.target = target;
    channel.valueType = lanes == 3 ? AttrType::F32x3 : AttrType::F32;
    for (const Curve::Keys& keys : curve.clips) {
        wem::SubTrack track;
        track.channel = channel.id;
        track.interp = keys.interp;
        track.times = keys.times;
        for (const Value& value : keys.values)
            for (usize c = 0; c < lanes; ++c) {
                const f32 v = value[c] * scale[c];
                const auto* bytes = reinterpret_cast<const u8*>(&v);
                track.values.insert(track.values.end(), bytes, bytes + sizeof(f32));
            }
        if (channel.initValue.empty())
            channel.initValue.assign(track.values.begin(), track.values.begin() + sizeof(T));
        std::vector<wem::SubTrackContainer>& containers = document.clips[keys.clip].containers;
        if (containers.empty())
            containers.emplace_back();
        containers.front().subTracks.push_back(std::move(track));
    }
    table.add(channel);
}

} // namespace

void RestateAddedLight(wem::Document& document, io::IContentProvider* provider,
                       const SlotPasses& blended, std::map<u32, BakedTexture>& baked,
                       wem::Diagnostics& diagnostics) {
    const wem::ProfileId profile = document.defaultProfile;
    if (provider == nullptr || profile != wem::ProfileId::Wow)
        return;
    std::set<u32> fading;
    for (const auto& [slot, passes] : blended)
        fading.insert(passes.begin(), passes.end());

    std::map<std::pair<u32, bool>, u32> made;
    const auto restated = [&](u32 texture, bool weighed) -> u32 {
        const auto [it, fresh] = made.try_emplace({texture, weighed}, wem::kInvalidIndex);
        if (!fresh || texture >= document.textures.size())
            return it->second;
        const auto bake = baked.find(texture);
        std::optional<tx::Texture> decoded;
        if (bake == baked.end())
            decoded = DecodeRgba8(*provider, document.textures[texture]);
        const tx::Texture* image = bake != baked.end() ? &bake->second.texture
                                   : decoded           ? &*decoded
                                                       : nullptr;
        if (image == nullptr || image->format() != tx::PixelFormat::RGBA8)
            return it->second;
        BakedTexture light =
            BakedTexture::WithAuthoredChain(LightOf(*image, weighed), tx::PixelFormat::BC3);
        if (bake != baked.end() && weighed && OnlyAdded(document, profile, texture)) {
            bake->second = std::move(light);
            it->second = texture;
        } else {
            it->second = AddBakedTexture(document, baked, BakeStem(document, texture) + "_light",
                                         std::move(light));
        }
        return it->second;
    };

    u32 count = 0;
    u32 unread = 0;
    for (u32 m = 0; m < document.models.size(); ++m) {
        wem::Model& model = document.models[m];
        wem::ProfileMaterialSet* set = model.setFor(profile);
        for (usize i = 0; set != nullptr && i < set->materials.size(); ++i) {
            wem::CommonMaterial& common = set->materials[i].InitCommon();
            wem::CombinersBody* body = common.combiners();
            for (usize s = 1; body != nullptr && s < body->stages.size(); ++s) {
                if (!AddsOver(common, s))
                    continue;
                const u32 texture = restated(body->stages[s].input.texture,
                                             body->stages[s].rgb == wem::CombinerOp::AddAlpha);
                ++(texture == wem::kInvalidIndex ? unread : count);
                if (texture != wem::kInvalidIndex)
                    body->stages[s].input.texture = texture;
            }
        }
        std::map<u32, bool> done; // a material by index: whether its picture was restated
        for (u32 slot = 0; set != nullptr && slot < model.materialSlots.size(); ++slot) {
            const std::optional<u32> material = DrawnMaterial(*set, slot);
            if (!material)
                continue;
            const wem::CommonMaterial& common = set->materials[*material].Common();
            const bool weighed = common.blend == wem::BlendMode::AdditiveAlpha;
            const wem::CombinerStage* stage = SoleTexture(common);
            // A cover's picture is right already; what fades it goes by its glow.
            const f32 over = stage != nullptr && common.blend == wem::BlendMode::AlphaBlend
                                 ? GlowOf(baked, stage->input.texture)
                                 : 0.0f;
            if (stage == nullptr ||
                (!weighed && over <= 0.0f && common.blend != wem::BlendMode::Additive))
                continue;
            const f32 glow = over > 0.0f ? over : 1.0f;
            const f32 power = FadePower(glow);
            const wem::MaterialChannelRef at{profile, slot, DrawnLook(*set, slot)};
            const bool fades = fading.contains(slot);
            const auto [seen, first] = done.try_emplace(*material, false);
            if (first) {
                const u32 texture =
                    over > 0.0f ? stage->input.texture : restated(stage->input.texture, weighed);
                if (texture == wem::kInvalidIndex) {
                    ++unread;
                    continue;
                }
                wem::TextureInput& input =
                    set->materials[*material].MutableCommon().combiners()->stages[0].input;
                input.texture = texture;
                if (weighed || over > 0.0f)
                    input.weight = std::pow(std::max(input.weight, 0.0f), power);
                seen->second = true;
                ++count;
            }
            if (!seen->second)
                continue;
            for (const u32 id : ChannelsOf(model, at, wem::Channel::TextureIndex))
                if (over <= 0.0f)
                    RewriteKeys<u32>(document, m, id, [&](u32& sheet) {
                        if (const u32 texture = restated(sheet, weighed);
                            texture != wem::kInvalidIndex)
                            sheet = texture;
                    });
            for (const u32 id : ChannelsOf(model, at, wem::Channel::Color))
                RewriteKeys<Value>(document, m, id, [&](Value& tint) {
                    for (f32& v : tint)
                        v = TintOver(v, glow);
                });
            for (const u32 id : ChannelsOf(model, at, wem::Channel::Alpha)) {
                if (!weighed && over <= 0.0f)
                    break;
                // Two frames fading into each other are two lights whose shares
                // add up to one; only how strong they are together is restated.
                f32 peak = 0.0f;
                const bool shares = fades && OnLayer(model, id);
                if (shares)
                    RewriteKeys<f32>(document, m, id, [&](f32& v) { peak = std::max(peak, v); });
                RewriteKeys<f32>(document, m, id, [&](f32& v) {
                    v = std::max(v, 0.0f);
                    v = !shares       ? std::pow(v, power)
                        : peak > 0.0f ? v * std::pow(peak, power - 1.0f)
                                      : v;
                });
            }
        }
    }
    if (count > 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(count) +
                             " material(s) that add light restated for a game that adds it "
                             "in linear light");
    if (unread > 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(unread) +
                             " material(s) that add light stay as authored, and may show too "
                             "bright: a texture did not decode");
}

void RestateParticleLight(wem::Document& document, io::IContentProvider* provider,
                          DrawnAsEffect asEffect, std::map<u32, BakedTexture>& baked,
                          wem::Diagnostics& diagnostics) {
    if (provider == nullptr || document.defaultProfile != wem::ProfileId::Wow)
        return;
    struct Made {
        u32 texture = wem::kInvalidIndex;
        f32 hides = 0.0f;
    };
    // The gain in quarters of a doubling.
    std::map<std::tuple<u32, Added, i32>, Made> made;
    const auto restated = [&](u32 texture, Added added, f32 gain = 1.0f) -> const Made& {
        const i32 step = static_cast<i32>(std::lround(std::log2(std::max(gain, 1.0f)) * 4.0f));
        const auto [it, fresh] = made.try_emplace({texture, added, step});
        if (!fresh || texture >= document.textures.size())
            return it->second;
        const auto bake = baked.find(texture);
        std::optional<tx::Texture> decoded;
        if (bake == baked.end())
            decoded = DecodeRgba8(*provider, document.textures[texture]);
        const tx::Texture* image = bake != baked.end() ? &bake->second.texture
                                   : decoded           ? &*decoded
                                                       : nullptr;
        if (image == nullptr || image->format() != tx::PixelFormat::RGBA8)
            return it->second;
        const bool chain = bake != baked.end() && bake->second.mips == BakedTexture::Mips::Authored;
        it->second.hides = HidingShare(*image);
        tx::Texture light =
            LightOfLevels(*image, chain, added, std::exp2(static_cast<f32>(step) / 4.0f));
        const char* const suffix = added == Added::Weighed  ? "_light"
                                   : added == Added::Tested ? "_lightcut"
                                   : added == Added::Whole  ? "_lightadd"
                                                            : "_lightover";
        it->second.texture = AddBakedTexture(
            document, baked,
            BakeStem(document, texture) + suffix +
                (step > 0 ? std::to_string(step) : std::string()),
            BakedTexture::WithAuthoredChain(std::move(light), tx::PixelFormat::BC3));
        return it->second;
    };

    u32 particles = 0;
    u32 ribbons = 0;
    u32 unread = 0;
    for (u32 m = 0; m < document.models.size(); ++m) {
        for (u32 n = 0; n < document.models[m].nodes.nodes.size(); ++n) {
            wem::Node& node = document.models[m].nodes.nodes[n];
            if (node.removed)
                continue;
            if (node.kind == wem::NodeKind::M2RibbonEmitter) {
                auto& ribbon = std::get<wem::M2RibbonEmitterPayload>(node.payload);
                const f32 glow = ribbon.blend == 2 ? GlowOf(baked, ribbon.texture) : 1.0f;
                if (glow <= 0.0f)
                    continue;
                if (ribbon.blend != 2) {
                    const Made& light = restated(ribbon.texture, Added::Weighed);
                    if (light.texture == wem::kInvalidIndex) {
                        ++unread;
                        continue;
                    }
                    ribbon.texture = light.texture;
                }
                const auto tint = [&](f32 v) { return TintOver(v, glow); };
                const auto fade = [&](f32 v) {
                    return std::pow(std::max(v, 0.0f), FadePower(glow));
                };
                ribbon.color = {tint(ribbon.color.x), tint(ribbon.color.y), tint(ribbon.color.z)};
                ribbon.alpha = fade(ribbon.alpha);
                std::vector<std::pair<u32, bool>> tracks; // a channel, and whether it is the colour
                for (const wem::AnimChannel& channel : document.models[m].animChannels.channels)
                    if (channel.target.kind == wem::TrackTarget::Kind::Node &&
                        channel.target.node == n) {
                        if (channel.target.channel == wem::Channel::Color &&
                            channel.valueType == AttrType::F32x3)
                            tracks.emplace_back(channel.id, true);
                        else if (channel.target.channel == wem::Channel::Alpha &&
                                 channel.valueType == AttrType::F32)
                            tracks.emplace_back(channel.id, false);
                    }
                for (const auto& [id, colour] : tracks) {
                    if (colour)
                        RewriteKeys<Value>(document, m, id, [&](Value& v) {
                            for (f32& c : v)
                                c = tint(c);
                        });
                    else
                        RewriteKeys<f32>(document, m, id, [&](f32& v) { v = fade(v); });
                }
                ++ribbons;
                continue;
            }
            if (node.kind != wem::NodeKind::M2ParticleEmitter)
                continue;
            auto& e = std::get<wem::M2ParticleEmitterPayload>(node.payload);
            if (node.native.find(kM2CornBendNative) != nullptr ||
                (e.flags & static_cast<u32>(::whiteout::m2::ParticleFlag::Refraction)) != 0 ||
                e.blend == 5 || e.blend == 6)
                continue; // A multiply is the same in both lights.
            const bool effect = asEffect != nullptr && asEffect(e);
            const bool covers = e.blend <= 2;
            const f32 crowd = OverlapGain(e);
            const f32 alphaPeak =
                e.alphas.empty() ? 1.0f : *std::max_element(e.alphas.begin(), e.alphas.end());
            if (covers) {
                if (effect) {
                    node.native.set(kM2CornLightNative, std::lround(kCoverPower * 1000.0f));
                } else if (const f32 glow = GlowOf(baked, e.texture); glow > 0.0f) {
                    for (Vector3f& c : e.colors)
                        c = {TintOver(c.x, glow), TintOver(c.y, glow), TintOver(c.z, glow)};
                    const f32 power = FadePower(glow);
                    for (f32& a : e.alphas)
                        a = std::min(std::pow(std::max(a, 0.0f), power) * std::pow(crowd, glow),
                                     1.0f);
                    ++particles;
                }
                continue;
            }
            const bool cuts = std::any_of(e.alphaCutoffs.begin(), e.alphaCutoffs.end(),
                                          [](f32 c) { return c > 0.0f; });
            // A PRE2 adds by the alpha, whatever the record's blend.
            const Added added = !effect || e.blend == 4
                                    ? (effect && cuts ? Added::Tested : Added::Weighed)
                                : e.blend == 3 ? Added::Whole
                                               : Added::Covers;
            // An effect's colour goes past 1. A PRE2's bytes do not: its alpha
            // takes what it has room for, and its picture the rest.
            const f32 room = std::clamp(1.0f / std::max(AddedLight(alphaPeak), 1e-3f), 1.0f, crowd);
            const Made& light = restated(e.texture, added, effect ? 1.0f : crowd / room);
            if (light.texture == wem::kInvalidIndex) {
                ++unread;
                continue;
            }
            e.texture = light.texture;
            if (effect) {
                const bool hides = added == Added::Covers;
                const f32 power = hides ? OverLinearPower(light.hides) : color::kAddedLightPower;
                node.native.set(kM2CornLightNative, std::lround(power * 1000.0f));
                const f32 by = std::pow(crowd, (hides ? 1.0f - light.hides : 1.0f) / power);
                if (e.colors.empty()) {
                    e.colorTimes = {0.0f};
                    e.colors = {{1.0f, 1.0f, 1.0f}};
                }
                for (Vector3f& c : e.colors)
                    c = c * by;
            } else {
                for (Vector3f& c : e.colors)
                    c = {TintOver(c.x, 1.0f), TintOver(c.y, 1.0f), TintOver(c.z, 1.0f)};
                for (f32& a : e.alphas)
                    a = std::min(AddedLight(a) * room, 1.0f);
            }
            ++particles;
        }
    }
    if (particles + ribbons > 0)
        diagnostics.info(
            wem::DiagCode::LossyKindConversion,
            std::to_string(particles) + " particle emitter(s) and " + std::to_string(ribbons) +
                " ribbon(s) that add light restated for a game that adds it in linear light");
    if (unread > 0)
        diagnostics.info(
            wem::DiagCode::LossyKindConversion,
            std::to_string(unread) +
                " particle emitter(s) or ribbon(s) that add light stay as authored, and may "
                "show too bright: a texture did not decode");
}

f32 OverlapGain(const wem::M2ParticleEmitterPayload& e) {
    constexpr u32 kSteps = 16;
    constexpr f32 kMostCrowd = 8.0f; // Past it the emitter's own travel thins it out in a game.
    std::vector<std::vector<f32>> colours, alphas, scales;
    for (const Vector3f& c : e.colors)
        colours.push_back({std::max({c.x, c.y, c.z})});
    for (const f32 a : e.alphas)
        alphas.push_back({a});
    for (const Vector2f& s : e.scales)
        scales.push_back({s.x * s.y});
    const layers::LifetimeTrack colour(e.colorTimes, colours);
    const layers::LifetimeTrack alpha(e.alphaTimes, alphas);
    const layers::LifetimeTrack scale(e.scaleTimes, scales);
    f32 quad = 0.0f; // The mean of what each value is over the life.
    f32 shown = 0.0f;
    f32 light = 0.0f;
    for (u32 i = 0; i < kSteps; ++i) {
        const f32 t = (static_cast<f32>(i) + 0.5f) / kSteps;
        const f32 v = std::max(colour.at(t, 0, 1.0f) * alpha.at(t, 0, 1.0f), 0.0f);
        quad += scale.at(t, 0, 0.0f) / kSteps;
        shown += v / kSteps;
        light += AddedLight(v) / kSteps;
    }
    const f32 twinkle = (e.twinkleScale.x + e.twinkleScale.y) * 0.5f;
    quad *= 4.0f * twinkle * twinkle;
    if (!(quad > 0.0f) || !(light > 0.0f) || e.emissionRate <= 0.0f || e.lifespan <= 0.0f)
        return 1.0f;

    // Where they are: the emitter's area, a quad around it, and their way.
    const f32 side = std::sqrt(quad);
    const f32 slowed = e.drag * e.lifespan;
    const f32 way = std::abs(e.speed) * e.lifespan *
                    (std::abs(slowed) > 1e-3f ? (1.0f - std::exp(-slowed)) / slowed : 1.0f);
    const bool ball = e.emitterType == 2;
    const f32 wide = ball ? 2.0f * std::max(e.width, e.length) : std::max(e.width, e.length);
    const f32 narrow = ball ? wide : std::min(e.width, e.length);
    const f32 area =
        (wide + side + way) *
        (narrow + side + 2.0f * way * std::clamp(std::abs(e.verticalRange), 0.0f, 1.0f));
    const f32 crowd = std::min(e.emissionRate * e.lifespan * quad / area, kMostCrowd);
    return std::max(AddedLight(crowd * shown) / (crowd * light), 1.0f);
}

RimFit FitRim(const Vector3f& fade, bool adds, f32 power) {
    const bool rimOnly = fade.y > fade.x;
    constexpr u32 kAngles = 200;
    std::array<f32, kAngles + 1> want{};
    for (u32 i = 0; i <= kAngles; ++i) {
        want[i] = std::pow(EdgeFadeAt(fade, static_cast<f32>(i) / kAngles), power);
    }
    RimFit best;
    f64 least = std::numeric_limits<f64>::max();
    for (f32 k = 0.0f; k <= 12.0f; k += 0.01f) {
        f64 error = 0.0;
        for (u32 i = 0; i <= kAngles; ++i) {
            const f32 away = 1.0f - static_cast<f32>(i) / kAngles;
            const f32 w = k * away * away;
            // A black rim under a falling alpha: what it leaves of the colour
            // rises by as much as it takes of the alpha.
            const f32 got =
                rimOnly ? std::min(w, 1.0f) : std::max(1.0f - w, 0.0f) * (adds ? 1.0f + w : 1.0f);
            error += static_cast<f64>(got - want[i]) * (got - want[i]);
        }
        if (error < least) {
            least = error;
            best = {rimOnly ? k : -k, static_cast<f32>(std::sqrt(error / (kAngles + 1)))};
        }
    }
    return best;
}

void CrossEdgeFades(wem::Document& document, io::IContentProvider* provider,
                    std::map<u32, BakedTexture>& baked, bool rims, wem::Diagnostics& diagnostics) {
    const wem::ProfileId profile = document.defaultProfile;
    if (profile != wem::ProfileId::Wow)
        return;
    std::optional<u32> matte;
    const auto colourOf = [&](u32 texture, Vector3f (*read)(const tx::Texture&)) {
        if (const auto bake = baked.find(texture); bake != baked.end())
            return read(bake->second.texture);
        if (provider != nullptr && texture < document.textures.size())
            if (const std::optional<tx::Texture> image =
                    DecodeRgba8(*provider, document.textures[texture]))
                return read(*image);
        return Vector3f{1.0f, 1.0f, 1.0f};
    };
    for (u32 m = 0; m < document.models.size(); ++m) {
        wem::Model& model = document.models[m];
        wem::ProfileMaterialSet* set = model.setFor(profile);
        std::set<u32> worn;
        std::set<u32> weighed;
        for (u32 slot = 0; set != nullptr && slot < model.materialSlots.size(); ++slot) {
            std::optional<u32> material = DrawnMaterial(*set, slot);
            if (!material)
                continue;
            const auto* block =
                std::get_if<wem::native::M2Material>(&set->materials[*material].Native());
            const wem::CommonMaterial& common = set->materials[*material].Common();
            const wem::CombinerStage* stage = SoleTexture(common);
            const bool adds = common.blend == wem::BlendMode::AdditiveAlpha;
            if (block == nullptr || block->edgeFade.z <= 0.0f || common.combiners() == nullptr ||
                common.combiners()->stages.empty() ||
                (!adds && common.blend != wem::BlendMode::AlphaBlend))
                continue;
            const f32 power =
                !rims  ? 1.0f
                : adds ? FadePower(1.0f)
                       : FadePower(stage != nullptr ? GlowOf(baked, stage->input.texture) : 0.0f);
            const wem::MaterialChannelRef at{profile, slot, DrawnLook(*set, slot)};
            if (!rims || stage == nullptr || wem::IsEnvironmentMapping(stage->input.mapping)) {
                const f32 shows = MeanEdgeFade(block->edgeFade, power);
                if (weighed.insert(*material).second)
                    set->materials[*material].InitCommon().combiners()->stages[0].input.weight *=
                        shows;
                // A track plays in place of the layer's own alpha.
                for (const u32 id : ChannelsOf(model, at, wem::Channel::Alpha))
                    if (OnLayer(model, id)) {
                        RewriteKeys<f32>(document, m, id, [&](f32& v) { v *= shows; });
                        break;
                    }
                char at100[48];
                std::snprintf(at100, sizeof(at100), "%.0f%% of its alpha", shows * 100.0f);
                diagnostics.info(wem::DiagCode::LossyKindConversion,
                                 "material '" + set->materials[*material].name +
                                     "': its edge fade goes out as what it leaves on average, " +
                                     at100,
                                 wem::ElementRef(wem::ElementKind::Slot, slot), profile);
                continue;
            }
            const RimFit fit = FitRim(block->edgeFade, adds, power);
            const bool rimOnly = fit.strength > 0.0f;

            // The rim is the slot's own: its tracks make it.
            if (!worn.insert(*material).second) {
                const u32 own = static_cast<u32>(set->materials.size());
                set->materials.push_back(wem::Material(set->materials[*material]));
                set->slotBindings[slot].byLook[at.look] = own;
                material = own;
                worn.insert(own);
            }
            for (u32 ordinal = set->materials[*material].Common().ordinalCount(); ordinal-- > 1;)
                (void)wem::RemoveLayer(model, profile, *material, ordinal);

            const std::vector<u32> alphas = ChannelsOf(model, at, wem::Channel::Alpha);
            const std::vector<u32> tints = ChannelsOf(model, at, wem::Channel::Color);
            Curve level = ProductOf(document, m, alphas, [](f32 v) { return v; });
            const Curve tint =
                ProductOf(document, m, tints, [](f32 v) { return color::SrgbToLinear(v); });
            wem::CommonMaterial& written = set->materials[*material].MutableCommon();
            // Only the full shader draws a rim, and it would have a lit card
            // mirror the sky.
            if (!wem::hasFlag(written.flags, wem::MaterialFlags::Unlit)) {
                if (!matte)
                    matte =
                        AddBakedTexture(document, baked, document.name + "_matte_orm", MatteOrm());
                wem::PbrDeferredBody body;
                body.set(wem::PbrSlot::BaseColor, written.combiners()->stages[0].input);
                wem::TextureInput orm;
                orm.texture = *matte;
                orm.uvSet = written.combiners()->stages[0].input.uvSet;
                orm.colorSpace = wem::ColorSpace::Linear;
                body.set(wem::PbrSlot::Orm, orm);
                written.body = std::move(body);
            }
            wem::TextureInput& input = *written.inputAt(0);
            // A track plays in place of the layer's own alpha.
            const bool keyed = std::any_of(alphas.begin(), alphas.end(),
                                           [&](u32 id) { return OnLayer(model, id); });
            const f32 strength = fit.strength * (keyed ? 1.0f : input.weight);
            // Added over black the surface dims to nothing. A blended one keeps
            // its colour best with its own as the rim's; but the game draws away
            // from the rim's, and from any lighter than a texel's that texel
            // would take light off the scene.
            const bool black = adds && !rimOnly;
            const Vector3f own = black
                                     ? Vector3f{0.0f, 0.0f, 0.0f}
                                     : colourOf(input.texture, rimOnly ? MeanColour : LeastColour);

            wem::FresnelFeature rim;
            rim.color = {own.x * tint.still[0], own.y * tint.still[1], own.z * tint.still[2]};
            rim.exponent = 2.0f;
            rim.outMin = 0.0f;
            rim.outMax = strength * level.still[0];
            wem::MaterialFeature feature;
            feature.id = wem::NextFeatureId(written.features);
            feature.layer = wem::kWholeMaterial;
            feature.payload = rim;
            written.features.push_back(feature);

            wem::TrackTarget target;
            target.kind = wem::TrackTarget::Kind::MaterialFeature;
            target.material = at;
            target.sub = feature.id;
            if (!level.clips.empty()) {
                target.channel = wem::Channel::Alpha;
                WriteCurve(document, m, target, level, strength);
            }
            if (!black && !tint.clips.empty()) {
                target.channel = wem::Channel::Color;
                WriteCurve(document, m, target, tint, own);
            }
            if (rimOnly) {
                // The rim has the alpha now, and next to none is left under it.
                // A track of zeros and ones is what hides the draw, and stays.
                std::vector<u32> taken;
                for (const u32 id : alphas) {
                    bool hides = !OnLayer(model, id);
                    RewriteKeys<f32>(document, m, id,
                                     [&](f32& v) { hides = hides && (v == 0.0f || v == 1.0f); });
                    if (!hides)
                        taken.push_back(id);
                }
                RemoveChannels(document, m, taken);
                input.weight = kLeastAlpha;
            }
            char off[48];
            std::snprintf(off, sizeof(off), "%.0f%% off over the angles)", fit.error * 100.0f);
            diagnostics.info(wem::DiagCode::FresnelFolded,
                             "material '" + set->materials[*material].name +
                                 "': its edge fade is Reforged's rim (" + off,
                             wem::ElementRef(wem::ElementKind::Slot, slot), profile);
        }
    }
}

} // namespace whiteout::flakes
